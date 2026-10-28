-- The addon test's sequence, with Ashita and the DLL stood in for (luajit tests/test_addons.lua, from the project
-- folder): the real addon/xiperf.lua loaded; a clock moved by hand; frames presented; the commands it queues and the
-- results it makes checked. Each addon "costs" a known CPU time per frame, so the ranking is known.
package.path = './addon/?.lua;' .. package.path
local fails, checks = 0, 0;
local function check(ok, what) checks = checks + 1; if (not ok) then fails = fails + 1; io.write('FAIL ' .. what .. '\n'); end end

-- a scratch install with a startup script
local tmp = os.tmpname(); os.remove(tmp); os.execute('mkdir -p ' .. tmp .. '/scripts');
local sf = io.open(tmp .. '/scripts/xi.txt', 'w');
sf:write('/addon load alpha\n/addon load xiperf\n# a comment\n/addon load beta\n/addon load gamma\n'); sf:close();

-- the clock (QueryPerformanceCounter at 1 MHz) and the game thread's CPU time, both moved by the test
local clock_us, cpu_ms = 0, 0;
local loaded = { alpha = true, beta = true, gamma = true };
local cost = { alpha = 0.5, beta = 0.05, gamma = 1.2 };   -- ms a frame each costs while loaded
local queued = {};
local realffi = require 'ffi';
local fakeC = setmetatable({
    QueryPerformanceFrequency = function (p) p[0] = 1000000; return 1; end,
    QueryPerformanceCounter = function (p) p[0] = clock_us; return 1; end,
}, { __index = function () return function () return 0; end; end });
local libfake = setmetatable({ xiperf_thread_ms = function () return cpu_ms; end, xiperf_install = function () return 1; end,
    xiperf_uncompressed = function () return 1; end, xiperf_glare = function () return 1; end, xiperf_vb = function () return 1; end,
    xiperf_net = function () return 1; end, xiperf_texpool = function () return 1; end, xiperf_sampler_start = function () return 1; end,
    xiperf_profile_busy = function () return 0; end }, { __index = function () return function () return 0; end; end });
package.loaded.ffi = setmetatable({ cdef = function () end, load = function () return libfake; end, C = fakeC, cast = function (_, v) return v; end },
    { __index = realffi });
package.loaded.common = true;
string.fmt = string.format;
package.loaded.chat = { header = function () return { append = function (_, m) return m; end }; end, message = function (m) return m; end };
package.loaded.imgui = setmetatable({}, { __index = function () return function () return false; end; end });
local said = {};
_G.print = function (m) said[#said + 1] = tostring(m); end
local cb = {};
_G.ashita = { events = { register = function (ev, _, fn) cb[ev] = fn; end }, memory = { find = function () return 0; end } };
_G.addon = { path = tmp .. '/', version = 'test' };
_G.AshitaCore = {
    GetInstallPath = function () return tmp .. '/'; end,
    GetDirect3DDevice = function () return 1; end,
    GetChatManager = function () return { QueueCommand = function (_, _, c)
        queued[#queued + 1] = c;
        local verb, n = c:match('^/addon (%a+) (.+)$');
        if (verb == 'unload') then loaded[n] = false; elseif (verb == 'load') then loaded[n] = true; end
    end }; end,
};

-- the scratch install's paths use \ in xiperf.lua (Windows): let io.open take them here
local real_open = io.open;
io.open = function (p, m) return real_open((p:gsub('\\', '/')), m); end
dofile('addon/xiperf.lua');
cb['load']();

-- a frame: 8.33 ms of wall time, the CPU time the loaded addons cost plus 4 ms of the game's own
local function frame()
    clock_us = clock_us + 8333;
    local c = 4;
    for n, on in pairs(loaded) do if (on) then c = c + cost[n]; end end
    cpu_ms = cpu_ms + c;
    cb['d3d_present']();
end
for _ = 1, 10 do frame(); end
local function cmd(s) local e = { command = s, blocked = false }; e.command = setmetatable({}, { __index = function (_, k)
    if (k == 'args') then return function () local a = {}; for w in s:gmatch('%S+') do a[#a + 1] = w; end return a; end; end
    if (k == 'match') then return function (_, p) return s:match(p); end; end end }); cb['command'](e); end
cmd('/xiperf addons 5');
check(said[#said]:find('Testing 3 addons, 5 s each', 1, true) ~= nil, 'starts with the 3 addons of the script (xiperf left out): ' .. tostring(said[#said]));
for _ = 1, 120 * 240 do frame(); end     -- (four minutes of frames: more than enough)
check(#queued == 18 and queued[1] == '/addon unload alpha' and queued[2] == '/addon load alpha' and queued[6] == '/addon load alpha'
      and queued[7] == '/addon unload beta' and queued[18] == '/addon load gamma', 'three pairs each, in turn: ' .. table.concat(queued, '; '));
check(loaded.alpha and loaded.beta and loaded.gamma, 'every addon loaded again at the end');
local res = nil; for _, l in ipairs(said) do if (l:find('^gamma')) then res = l; end end
local order = {}; for _, l in ipairs(said) do local n = l:match('^(%a+)%s+[%+%-]'); if (n) then order[#order + 1] = n; end end
check(table.concat(order, ',') == 'gamma,alpha,beta', 'ranked by what they cost: ' .. table.concat(order, ','));
check(res ~= nil and res:find('-1.20 ms', 1, true) ~= nil, 'gamma saves its 1.2 ms a frame: ' .. tostring(res));
-- stop: the one out is loaded back
queued = {};
cmd('/xiperf addons 5 alpha beta');
for _ = 1, 120 * 8 do frame(); end      -- (into alpha's run without it: with it takes 6 s)
cmd('/xp addons stop');   -- (the short form)
check(queued[1] == '/addon unload alpha' and queued[#queued] == '/addon load alpha' and loaded.alpha, 'stopped: the addon out is loaded back: ' .. table.concat(queued, '; '));
os.execute('rm -rf ' .. tmp);
print = function (...) io.write(table.concat({ ... }, ' '), '\n'); end
print(('test_addons.lua: %d checks, %d failed'):format(checks, fails));
os.exit(fails == 0 and 0 or 1);
