-- Isolated PLAYER script with the same interface, event and VFS boundaries.
local registration = assert(io.open('openmw/omwse.omwscripts', 'r'))
local entry = assert(registration:read('*a'):match('^PLAYER: ([%w_/.]+)%s*$'))
registration:close()
local now, mode = 0, nil
local mailbox, fault, reads, closes = nil, nil, 0, 0
local nonce = '0123456789abcdef'
local ready = 'OMWSE1 ' .. nonce .. ' 0 ready -\n'
local session, events, lines = {}, {}, {}
local player = {dead = false}
local self = {cell = 'shop', object = player}
local npc = {cell = 'shop', valid = true, enabled = true, isNpc = true,
    id = '0x10', recordId = 'trader', name = 'Лада',
    isValid = function(o) return o.valid end}
local function hex(s)
    return (s:gsub('.', function(c) return string.format('%02x', c:byte()) end))
end

function self:sendEvent(event, result)
    assert(event == 'OmwseResult')
    events[#events + 1] = result
end

local section = {}
function section:setLifeTime(value) assert(value == 1) end
function section:get(key) return session[key] end
function section:set(key, value) session[key] = value end

local file = {}
function file:read(limit)
    assert(limit > 4096 and limit < 5000)
    reads = reads + 1
    if fault == 'read' then error('read failure') end
    return mailbox:sub(1, limit)
end
function file:close() closes = closes + 1 end

local modules = {
    ['openmw.interfaces'] = {UI = {getMode = function() return mode end}},
    ['openmw.core'] = {getRealTime = function() return now end, isWorldPaused = function() return true end},
    ['openmw.self'] = self,
    ['openmw.storage'] = {
        LIFE_TIME = {GameSession = 1},
        playerSection = function(key) assert(key == 'OMWSE_RequestIds'); return section end,
    },
    ['openmw.types'] = {
        NPC = {objectIsInstance = function(o) return o.isNpc end, record = function(o)
            if fault == 'record' then error('missing NPC record') end
            return {name = o.name}
        end},
        Actor = {isDead = function(o) return o.dead end},
    },
    ['openmw.vfs'] = {open = function(path)
        assert(path == 'omwse/reply.txt')
        if fault == 'open' then error('missing') end
        if mailbox then return file end
    end},
}

local script, api
local function reload()
    local env = setmetatable({
        require = function(name) return assert(modules[name], name) end,
        print = function(line) lines[#lines + 1] = line end,
    }, {__index = _G})
    script = assert(loadfile('openmw/' .. entry, 't', env))()
    assert(script.interfaceName == 'OMWSE')
    api = script.interface
    assert(api.version == 1)
    modules['openmw.interfaces'].OMWSE = api
end

local function enter(actor, nextMode)
    local old = mode
    mode = nextMode or 'Dialogue'
    script.eventHandlers.UiModeChanged({oldMode = old, newMode = mode, arg = actor})
end

local function tick(seconds)
    now = now + (seconds or 0.1)
    script.engineHandlers.onFrame(0)
end

local function reply(id, status, payload)
    return string.format('OMWSE1 %s %d %s %s\n', nonce, id, status, payload)
end

local service = 'example.echo'
reload()
assert(api.dialogue() == nil and api.request(service, 'test') == nil)
enter(npc, 'Barter')
assert(api.dialogue() == nil)
enter({})
assert(api.dialogue() == nil)
enter(npc)
assert(api.dialogue() == npc)
assert(api.request(service, 'test') == nil)
for _, invalid in ipairs({'', 'OMWSE1 1234 0 ready -\n', ready:upper(), ready .. ready,
        ready:sub(1, -2), reply(1, 'ready', '-'), reply(4294967296, 'error', '-')}) do
    mailbox = invalid
    assert(api.request(service, 'test') == nil)
end
mailbox = ready
for _, bad in ipairs({'', 'missing', '.a', 'a.', 'a.b.c', 'A.test', 'a.2', 'a.é', 'a.hello-world',
        'a.' .. string.rep('b', 63), 'a.b\n'}) do
    assert(api.request(bad, 'test') == nil)
end
for _, bad in ipairs({'', '  ', 'a\nb', '\0', '\127', '\194\128', '\192\128', '\237\160\128',
        '\244\144\128\128', '\226\130', string.rep('a',1025)}) do
    assert(api.request(service, bad) == nil)
end
for field, limit in pairs({name = 256, id = 128, recordId = 128}) do
    local old = npc[field]
    npc[field] = string.rep('a', limit + 1)
    assert(api.request(service, 'test') == nil)
    npc[field] = old
end
fault = 'record'
assert(api.request(service, 'test') == nil)
fault = nil
assert(#lines == 0)
local text = 'Привет, мир!'
assert(api.request(service, text) == 1)
assert(api.request(service, text) == nil)
assert(lines[1] == table.concat({'[OMWSE1]', nonce, '1', service, hex(npc.recordId),
    hex(npc.id), hex(npc.name), hex(text)}, ' '))
local answer = 'Добрый день!'
local before = reads
tick()
tick(0)
assert(reads == before + 1 and #events == 0)
for _, bad in ipairs({reply(2,'ok','61'), reply(1,'ok','f'), reply(1,'ok','00'),
        reply(1,'ok',hex('#markup')), reply(1,'ok','ff'), reply(1,'ok',string.rep('61',2049)),
        reply(1,'ok','ef') .. ready, string.rep('a', 10000)}) do
    mailbox = bad
    tick()
    assert(#events == 0)
end
mailbox = reply(1, 'ok', hex(answer))
fault = 'read'
tick()
fault = 'open'
tick()
assert(reads == closes and #events == 0)
fault = nil
tick()
tick()
assert(#events == 1 and events[1].ok and events[1].id == 1)
assert(events[1].service == service and events[1].text == answer)
assert(api.request(service, string.rep('é',512)) == 2)
mailbox = reply(2, 'error', '-')
tick()
assert(#events == 2 and events[2].id == 2 and not events[2].ok and not events[2].text)
assert(api.request(service, 'timeout') == 3)
tick(31)
assert(#events == 3 and not events[3].ok and events[3].id == 3)

-- Rollback must not recycle a pending ID, even when the file still says ready.
mailbox = ready
assert(api.request(service, 'old') == 4)
reload()
script.engineHandlers.onLoad({})
assert(not api.dialogue())
enter(npc)
assert(api.request(service, 'new') == 5)
mailbox = reply(4, 'ok', hex('late'))
tick()
assert(#events == 3)
enter(npc, 'Barter')
enter(npc)
mailbox = reply(5, 'ok', hex('another dialogue'))
tick()
assert(#events == 3)

for _, mutate in ipairs({
    function() npc.dead = true end,
    function() player.dead = true end,
    function() npc.valid = false end,
    function() npc.enabled = false end,
    function() npc.cell = 'street' end,
    function() self.cell = 'street' end,
    function() mode = 'Inventory' end,
    function() enter(nil) end,
    function() enter(npc) end,
    function() script.engineHandlers.onLoad({}) end,
}) do
    enter(npc)
    local id = assert(api.request(service, 'pending'))
    mutate()
    mailbox = reply(id,'ok',hex('late'))
    tick()
    assert(#events == 3)
    npc.valid, npc.enabled, npc.dead, player.dead = true, true, false, false
    npc.cell, self.cell = 'shop', 'shop'
end

enter(npc)
mailbox = reply(210, 'error', '-')
assert(api.request(service, 'restart') == 211)
nonce = string.rep('a',32)
mailbox = reply(0, 'ready', '-')
tick()
assert(#events == 4 and not events[4].ok and events[4].id == 211)
assert(api.request('a.' .. string.rep('b',62), 'hello') == 1)
local long = string.rep('🪶',512)
mailbox = reply(1, 'ok', hex(long))
tick()
assert(#events == 5 and events[5].text == long)
mailbox = reply(4294967295, 'error', '-')
assert(api.request(service, 'overflow') == nil)
assert(reads == closes)
print('OMWSE Lua interface and mailbox: OK')
