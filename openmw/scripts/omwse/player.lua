-- One non-blocking request per player. Never carry work across dialogue boundaries.
local core = require('openmw.core')
local I = require('openmw.interfaces')
local self = require('openmw.self')
local storage = require('openmw.storage')
local types = require('openmw.types')
local vfs = require('openmw.vfs')

local MAX_ID = 4294967295
local TIMEOUT, POLL = 31, 0.05
local actor, cell, pending, stack, awaiting
local encode, decode = {}, {}
for n = 0, 255 do
    local char, hex = string.char(n), string.format('%02x', n)
    encode[char], decode[hex] = hex, char
end

-- LuaJIT does not require the Lua 5.3 utf8 library. Reject C0/C1, DEL,
-- overlong sequences, surrogates and code points beyond U+10FFFF.
local function validText(s, limit)
    if type(s) ~= 'string' or #s == 0 or #s > limit or not s:find('%S')
        or s:find('[%z\1-\31\127]') then return false end
    local i = s:find('[\128-\255]')
    while i do
        local first, second = s:byte(i, i + 1)
        if first < 194 or first > 244 or not second or second < 128 or second > 191
            or ((first == 194 or first == 224) and second < 160)
            or (first == 237 and second >= 160)
            or (first == 240 and second < 144)
            or (first == 244 and second >= 144) then return false end
        local width = first < 224 and 2 or (first < 240 and 3 or 4)
        for j = i + 2, i + width - 1 do
            local b = s:byte(j)
            if not b or b < 128 or b > 191 then return false end
        end
        i = s:find('[\128-\255]', i + width)
    end
    return true
end

local function readReply()
    local opened, file = pcall(vfs.open, 'omwse/reply.txt')
    if not opened or not file then return end
    -- Read more than the maximum legal frame, never the whole file.
    local ok, line = pcall(file.read, file, 4160)
    pcall(file.close, file)
    if not ok or type(line) ~= 'string' or #line >= 4160 then return end
    local nonce, number, status, payload =
        line:match('^OMWSE1 ([0-9a-f]+) (%d+) ([a-z]+) ([0-9a-fA-F%-]+)\n$')
    if not nonce or #nonce < 16 or #nonce > 32 or #number > 10 then return end
    if number == '0' and status == 'ready' and payload == '-' then return nonce, 0 end
    local id = tonumber(number)
    if number:sub(1,1) == '0' or id > MAX_ID then return end
    if status == 'error' and payload == '-' then return nonce, id end
    if status ~= 'ok' or #payload > 4096 or #payload % 2 ~= 0 or payload:find('-', 1, true) then return end
    local text = payload:lower():gsub('..', decode)
    if validText(text, 2048) and not text:find('#', 1, true) then
        return nonce, id, text
    end
end

local function clear()
    actor, cell, pending, stack, awaiting = nil, nil, nil, nil, nil
end

local function present()
    return actor and actor:isValid() and actor ~= self.object
        and types.NPC.objectIsInstance(actor) and actor.enabled
        and not types.Actor.isDead(actor) and not types.Actor.isDead(self.object)
        and cell ~= nil and actor.cell == cell and self.cell == cell
end

local services = {Travel = true, Barter = true}

-- UI.modes is a live view. Compare it to our own snapshot, including every
-- mode below Dialogue. Only accept one observed push or pop per event.
local function sync(data)
    local modes = I.UI.modes
    local n = #modes
    local top = modes[n]
    if not top or top ~= I.UI.getMode() or (data and top ~= data.newMode) then return false end
    if data and top == 'Dialogue' and data.arg then
        actor, cell, stack, awaiting = data.arg, self.cell, {}, nil
        for i = 1, n do
            if type(modes[i]) ~= 'string' or (i < n and modes[i] == 'Dialogue') then return false end
            stack[i] = modes[i]
        end
        return present()
    end
    if not present() or (awaiting and top ~= awaiting) then return false end
    local previous = #stack
    local old = stack[previous]
    for i = 1, math.min(n, previous) do
        if modes[i] ~= stack[i] then return false end
    end
    if n == previous then return not data and not awaiting end
    local push = n == previous + 1 and
        ((old == 'Dialogue' and services[top]) or (top == 'Journal' and (old == 'Dialogue' or services[old])))
    local pop = n == previous - 1 and (services[old] or old == 'Journal')
    if not push and not pop then return false end

    -- Other scripts may query us after the stack changes but before the
    -- queued UiModeChanged event supplies the target. Never expose it yet.
    if not data then
        pending, awaiting = nil, top
        return true
    end
    if data.oldMode ~= old then return false end
    if push and services[top] then
        if data.arg ~= actor then return false end
    elseif data.arg ~= nil then return false end
    if push then stack[n] = top else stack[previous] = nil end
    awaiting = nil
    return true
end

local function dialogue()
    if not actor then return nil end
    local ok, valid = pcall(sync)
    if not ok or not valid then clear()
    elseif not awaiting and stack[#stack] == 'Dialogue' then return actor end
    return nil
end

local function onMode(data)
    pending = nil
    local ok, valid = pcall(sync, data)
    if not ok or not valid then clear() end
end

local function request(service, text)
    if not dialogue() or pending or type(service) ~= 'string' or #service > 64
        or not service:match('^[a-z][a-z0-9_]*%.[a-z][a-z0-9_]*$')
        or not validText(text, 1024) then return nil end
    local found, npc = pcall(types.NPC.record, actor)
    if not found or not npc then return nil end
    local record, instance, name = actor.recordId, actor.id, npc.name
    if not validText(record, 128) or not validText(instance, 128) or not validText(name, 256) then return nil end
    local nonce, acknowledged = readReply()
    if not nonce then return nil end

    -- Saves can be restored in any order. Keep the high-water mark outside
    -- the save file, including requests that never got a reply.
    local ids = storage.playerSection('OMWSE_RequestIds')
    ids:setLifeTime(storage.LIFE_TIME.GameSession)
    local previous = ids:get(nonce) or 0
    if type(previous) ~= 'number' or previous < 0 or previous % 1 ~= 0 then return nil end
    local id = math.max(previous, acknowledged) + 1
    if id > MAX_ID then return nil end
    ids:set(nonce, id)
    local now = core.getRealTime()
    pending = { id = id, service = service, nonce = nonce, expires = now + TIMEOUT, poll = now }
    local function hex(s) return (s:gsub('.', encode)) end
    print(string.format('[OMWSE1] %s %.0f %s %s %s %s %s', nonce, id, service,
        hex(record), hex(instance), hex(name), hex(text)))
    return id
end

local function finish(text)
    local job = pending
    pending = nil
    self:sendEvent('OmwseResult', {
        id = job.id, service = job.service, ok = text ~= nil, text = text,
    })
end

local function onFrame()
    if not dialogue() or not pending then return end
    local now = core.getRealTime()
    if now >= pending.expires then return finish(nil) end
    if now < pending.poll then return end
    pending.poll = now + POLL
    local nonce, id, text = readReply()
    if nonce and nonce ~= pending.nonce then return finish(nil) end
    if id == pending.id then finish(text) end
end

return {
    interfaceName = 'OMWSE',
    interface = {version = 1, dialogue = dialogue, request = request},
    engineHandlers = {onFrame = onFrame, onLoad = clear},
    eventHandlers = {UiModeChanged = onMode},
}
