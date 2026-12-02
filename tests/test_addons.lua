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
-- older builds' DLLs beside it (and this one's: version 'test')
for _, n in ipairs({ 'xiperf.dll', 'xiperf-2.1.dll', 'xiperf-test.dll', 'other.dll' }) do local f = io.open(tmp .. '/' .. n, 'w'); f:write('x'); f:close(); end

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
local sample_ms, uncomp_calls = nil, 0;
local sbguard_on = nil;   -- (the state-block guard, as the addon last set it)
local prio = nil;         -- (the priority level the addon last asked for: 0 as it was, 1 normal, 2 above, 3 high)
local held = false;       -- (a Windows job holds the game's priority: set, but not changed)
local glare_on = false;   -- (the benchmark's test: the game is 1 ms slower a frame with the glare fix off)
local libfake = setmetatable({ xiperf_thread_ms = function () return cpu_ms; end, xiperf_install = function () return 1; end,
    xiperf_uncompressed = function () uncomp_calls = uncomp_calls + 1; return 1; end, xiperf_glare = function (_, on) glare_on = on == 1; return 1; end, xiperf_vb = function () return 1; end,
    xiperf_net = function () return 1; end, xiperf_texpool = function () return 1; end,
    xiperf_sbguard = function (_, on) sbguard_on = on == 1; return 1; end, xiperf_priority = function (l) prio = l; return held and -1 or 1; end, xiperf_priority_held = function () return held and 5 or 0; end, xiperf_sampler_start = function (_, ms) sample_ms = ms; return 1; end,
    xiperf_profile_busy = function () return 0; end, xiperf_now = function () return clock_us / 1e6; end,
    -- (the unload handed to the DLL: here made at once, as the DLL does at its next Present)
    xiperf_unload_later = function () sbguard_on = false; prio = 0; return 1; end }, { __index = function () return function () return 0; end; end });
package.loaded.ffi = setmetatable({ cdef = function () end, load = function () return libfake; end, C = fakeC, cast = function (_, v) return v; end },
    { __index = realffi });
package.loaded.common = true;
string.fmt = string.format;
package.loaded.chat = { header = function () return { append = function (_, m) return m; end }; end, message = function (m) return m; end };
package.loaded.imgui = setmetatable({}, { __index = function () return function () return false; end; end });
local said = {};
_G.print = function (m) said[#said + 1] = tostring(m); end
local cb = {};
_G.ashita = { events = { register = function (ev, _, fn) cb[ev] = fn; end }, memory = { find = function () return 0; end },
    fs = { get_dir = function () return { 'xiperf.dll', 'xiperf-2.1.dll', 'xiperf-test.dll' }; end } };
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
local real_open, real_remove = io.open, os.remove;
io.open = function (p, m) return real_open((p:gsub('\\', '/')), m); end
os.remove = function (p) return real_remove((p:gsub('\\', '/'))); end
local function exists(n) local f = real_open(tmp .. '/' .. n, 'r'); if (f) then f:close(); end return f ~= nil; end
-- the update check (xiupdate.lua) off here: the test never reaches the network
os.execute('mkdir -p ' .. tmp .. '/config/addons/xiperf');
local uf = real_open(tmp .. '/config/addons/xiperf/update.txt', 'w'); uf:write('on=0\nlast=0\nlatest=v9.0\n'); uf:close();
dofile('addon/xiperf.lua');
cb['load']();
check(sbguard_on == nil, 'nothing switched at load: the fixes go on at the first frame (the thread that draws)');
cb['d3d_present']();
check(not exists('xiperf.dll') and not exists('xiperf-2.1.dll') and exists('xiperf-test.dll') and exists('other.dll'),
      'older builds\' DLLs removed (listed from the folder), this one and others kept');
check(sbguard_on == true, 'the state-block guard on at load');
check(prio == 2, 'the game above normal priority at load (the default): ' .. tostring(prio));

-- a frame: 8.33 ms of wall time, the CPU time the loaded addons cost plus 4 ms of the game's own
local function frame()
    clock_us = clock_us + 8333 + (glare_on and 0 or 1000);
    local c = glare_on and 4 or 5;
    for n, on in pairs(loaded) do if (on) then c = c + cost[n]; end end
    cpu_ms = cpu_ms + c;
    cb['d3d_present']();
end
for _ = 1, 10 do frame(); end
local function cmd(s) local e = { command = s, blocked = false }; e.command = setmetatable({}, { __index = function (_, k)
    if (k == 'args') then return function () local a = {}; for w in s:gmatch('%S+') do a[#a + 1] = w; end return a; end; end
    if (k == 'match') then return function (_, p) return s:match(p); end; end end }); cb['command'](e);
    frame(); end   -- (a command is made at the next frame, on the thread that draws)
-- /xp status starts with the build running and when it loaded (a picture of a fix is checked against the build that has it)
said = {};
cmd('/xp status');
check(said[1] ~= nil and said[1]:find('^xiperf ' .. addon.version:gsub('%.', '%%.') .. ' running, loaded at %d%d:%d%d:%d%d%.$') ~= nil,
      '/xp status: the build and when it loaded, first: ' .. tostring(said[1]));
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
-- a name not among them (Ashita cannot list its addons here: the startup script's are the ones) refused, nothing queued
queued = {};
cmd('/xiperf addons 5 zzz');
check(#queued == 0 and said[#said]:find('No loaded addon called zzz', 1, true) ~= nil, '/xp addons 5 zzz refused (from the script\'s list): ' .. said[#said]);
-- stop: the one out is loaded back
queued = {};
cmd('/xiperf addons 5 alpha beta');
for _ = 1, 120 * 8 do frame(); end      -- (into alpha's run without it: with it takes 6 s)
cmd('/xp addons stop');   -- (the short form)
check(queued[1] == '/addon unload alpha' and queued[#queued] == '/addon load alpha' and loaded.alpha, 'stopped: the addon out is loaded back: ' .. table.concat(queued, '; '));
-- xiperf unloaded while the test runs: the addon out is loaded back too
queued = {};
cmd('/xiperf addons 5 beta');
for _ = 1, 120 * 8 do frame(); end
cb['unload']();
check(queued[1] == '/addon unload beta' and queued[#queued] == '/addon load beta' and loaded.beta, 'unloading xiperf mid-test loads the addon out back: ' .. table.concat(queued, '; '));
check(sbguard_on == false, 'unloading xiperf turns the state-block guard off (everything held let go of)');
check(prio == 0, 'unloading xiperf puts the game\'s priority back as it was: ' .. tostring(prio));
-- a switch with no on or off says what it is, and changes nothing
local n0 = uncomp_calls;
cmd('/xp compression');
check(uncomp_calls == n0 and said[#said]:find('Texture compression is off', 1, true) ~= nil, 'no argument: the switch\'s state said, nothing changed: ' .. said[#said]);
cmd('/xp compression on');
check(uncomp_calls == n0 + 1, 'compression on');
do  -- the command's own thread changes nothing: the switch is made at the next frame
    local e = { blocked = false, command = setmetatable({}, { __index = function (_, k)
        if (k == 'args') then return function () return { '/xp', 'compression', 'off' }; end; end end }) };
    cb['command'](e);
    check(e.blocked and uncomp_calls == n0 + 1, 'a command blocked, and nothing switched on its own thread');
    frame();
    check(uncomp_calls == n0 + 2, 'the command made at the next frame');
    cmd('/xp compression on');
end
-- the state-block guard: off remembered in xiperf.cfg, on again
cmd('/xp blocks off');
local cf = io.open(tmp .. '/xiperf.cfg', 'r'); local ct = cf and cf:read('*a') or ''; if (cf) then cf:close(); end
check(sbguard_on == false and ct:find('blocks=off', 1, true) ~= nil, '/xp blocks off: the guard off, remembered: ' .. ct);
cmd('/xp blocks on');
check(sbguard_on == true, '/xp blocks on');
-- the game's priority: high remembered, a wrong word refused
cmd('/xp priority high');
local pf = io.open(tmp .. '/xiperf.cfg', 'r'); local pt = pf and pf:read('*a') or ''; if (pf) then pf:close(); end
check(prio == 3 and pt:find('priority=high', 1, true) ~= nil and said[#said]:find('high', 1, true) ~= nil, '/xp priority high: set, remembered: ' .. said[#said] .. ' / ' .. pt);
cmd('/xp priority fast');
check(prio == 3 and said[#said]:find('takes normal, above or high', 1, true) ~= nil, '/xp priority fast refused, nothing changed: ' .. said[#said]);
cmd('/xp priority');
check(said[#said]:find('is high', 1, true) ~= nil, '/xp priority says what it is: ' .. said[#said]);
-- a job holding the game's priority (2.49): said so, nothing changed or remembered
held = true;
cmd('/xp priority above');
pf = io.open(tmp .. '/xiperf.cfg', 'r'); pt = pf and pf:read('*a') or ''; if (pf) then pf:close(); end
check(said[#said]:find('Windows keeps', 1, true) ~= nil and pt:find('priority=high', 1, true) ~= nil, '/xp priority above, held by a job: said, not remembered: ' .. said[#said] .. ' / ' .. pt);
cmd('/xp priority');
check(said[#said]:find('Windows keeps', 1, true) ~= nil, '/xp priority while held says so: ' .. said[#said]);
held = false;
-- /xp sample with no number keeps the threshold last set
cmd('/xp sample 80'); cmd('/xp sample off'); cmd('/xp sample');
check(sample_ms == 80, '/xp sample without a number keeps the last threshold: ' .. tostring(sample_ms));
-- what is not a number, or not on or off, is refused; a number out of range is brought in and said so (2.31)
cmd('/xp sample 2');
check(sample_ms == 5 and said[#said]:find('(5 ms is the least)', 1, true) ~= nil, '/xp sample 2: 5 ms, said: ' .. said[#said]);
cmd('/xp sample x');
check(sample_ms == 5 and said[#said]:find('not a number', 1, true) ~= nil, '/xp sample x refused: ' .. said[#said]);
cmd('/xp sample 80');
cmd('/xp glare on');
cmd('/xp glare maybe');
check(glare_on and said[#said]:find('takes on or off', 1, true) ~= nil, '/xp glare maybe refused, nothing changed: ' .. said[#said]);
cmd('/xp profile x');
check(said[#said]:find('not a number', 1, true) ~= nil, '/xp profile x refused: ' .. said[#said]);
cmd('/xp bench x');
check(said[#said]:find('not a number', 1, true) ~= nil and glare_on, '/xp bench x refused, no benchmark: ' .. said[#said]);
-- /xp off: every fix off, the game as without xiperf, what is remembered kept; /xp on: back as it was
cmd('/xp off');
local cf0 = io.open(tmp .. '/xiperf.cfg', 'r'); local ct0 = cf0 and cf0:read('*a') or ''; if (cf0) then cf0:close(); end
check(not glare_on and sbguard_on == false and prio == 0 and said[#said]:find('xiperf off', 1, true) ~= nil and ct0:find('blocks=off', 1, true) == nil,
      '/xp off: the fixes off, nothing remembered changed: ' .. said[#said] .. ' / ' .. ct0);
cmd('/xp on');
check(glare_on and sbguard_on == true and prio == 3 and said[#said]:find('xiperf on', 1, true) ~= nil, '/xp on: back as they were, high priority too: ' .. said[#said] .. ' ' .. tostring(prio));
-- the benchmark: the fixes off every other 5 s, the glare fix saving 1 ms a frame of wall and CPU time
cmd('/xp glare on');
said = {};
cmd('/xp bench 40');
check(said[1] ~= nil and said[1]:find('Benchmark for 40 s', 1, true) ~= nil, 'the benchmark starts: ' .. tostring(said[1]));
local offs = 0;
for _ = 1, 120 * 45 do frame(); if (not glare_on) then offs = offs + 1; end end
local verdict, onrow = nil, nil;
for _, l in ipairs(said) do if (l:find('^With them on')) then verdict = l; end if (l:find('^fixes on')) then onrow = l; end end
check(offs > 120 * 15 and offs < 120 * 25, 'off about half the time: ' .. offs .. ' frames');
check(glare_on, 'the fixes on again at the end');
check(verdict ~= nil and verdict:find('-1.00 ms game thread', 1, true) ~= nil and verdict:find('+12.0% frame rate', 1, true) ~= nil,
      'the saving measured: ' .. tostring(verdict));
check(onrow ~= nil and onrow:find('120.0 fps', 1, true) ~= nil, 'the on half at 120 fps: ' .. tostring(onrow));
cmd('/xp bench 40');
for _ = 1, 120 * 7 do frame(); end
local wasoff = not glare_on;
cmd('/xp bench stop');
check(wasoff and glare_on and said[#said]:find('stopped', 1, true) ~= nil, 'stopped while off: the fixes on again');
-- unloaded while the benchmark has the fixes off: none is turned back on from the unload (Ashita runs it on the
-- thread the command came on, while the game draws); the DLL turns everything off at its next frame
cmd('/xp bench 40');
for _ = 1, 120 * 7 do frame(); end
wasoff = not glare_on;
cb['unload']();
check(wasoff and not glare_on and sbguard_on == false, 'unloaded mid-benchmark: no fix turned back on from the unload');
cmd('/xp bench stop');
check(said[#said]:find('not running', 1, true) ~= nil, 'the benchmark stopped by the unload');
cmd('/xp on');   -- (the test goes on with this addon: its fixes back)
-- /xp update: the check's state, from config\addons\xiperf\update.txt
cmd('/xp update');
check(said[#said]:find('Update check off; latest release: v9.0, newer', 1, true) ~= nil, '/xp update says the check\'s state: ' .. said[#said]);
-- the report has each fix's counts: texture reuse's made, handed back, kept and let go of
libfake.xiperf_texpool_stats = function (t) t[0] = 1; t[1] = 40; t[2] = 25; t[3] = 30; t[4] = 2; t[5] = 3; t[6] = 0.5; t[8] = 24; end
-- which thread the stall log samples, against the one seen drawing: said in status and the report
libfake.xiperf_stats = function (t) for i = 0, 15 do t[i] = 0; end t[10] = 5; t[12] = 7; end
said = {};
cmd('/xp status');
local wl = nil; for _, l in ipairs(said) do if (l:find('samples thread', 1, true)) then wl = l; end end
check(wl == 'Stall log samples thread 5, NOT the one that draws (7).', 'status: the stall log\'s thread against the one drawing: ' .. tostring(wl));
libfake.xiperf_stats = function (t) for i = 0, 15 do t[i] = 0; end t[10] = 7; t[11] = 7; t[12] = 7; end
cmd('/xp report');
local rf = io.open(tmp .. '/report.txt', 'r');
local rt = rf and rf:read('*a') or ''; if (rf) then rf:close(); end
check(rt:find('reuse: on', 1, true) ~= nil and rt:find('reuse counts: 40 made, 25 handed back, 30 kept, 2 let go of, 3 kept now (0.5 of 24 MB)', 1, true) ~= nil,
      'the report has texture reuse\'s counts: ' .. rt);
check(rt:find('threads: stall log samples thread 7, the one that draws; profile samples thread 7, the one that draws', 1, true) ~= nil,
      'the report: the threads sampled, and whether they draw');
check(rt:find('^xiperf %d') ~= nil and rt:find('\nashita: ', 1, true) ~= nil and rt:find('\nd3d8: ', 1, true) ~= nil
      and said[#said]:find('issues', 1, true) ~= nil, 'the report: the suite\'s part (xireport) first, and where to paste it said');
-- the addons Ashita has loaded, when it can list them (a fresh load of the addon)
do local names = { 'alpha', 'xiperf', 'gamma' };
    AddonManager = { Count = function () return #names; end, Get = function (_, i) return names[i]; end }; end
dofile('addon/xiperf.lua');
cb['load']();
cmd('/xiperf addons 5');
check(said[#said]:find('Testing 2 addons', 1, true) ~= nil, 'the addons loaded now, xiperf left out: ' .. said[#said]);
cmd('/xiperf addons stop');
-- an addon named that is not loaded: refused; one that is: "1 addon", and the time for one
cmd('/xiperf addons 5 x');
check(said[#said]:find('No loaded addon called x', 1, true) ~= nil, '/xp addons 5 x refused: ' .. said[#said]);
cmd('/xiperf addons 5 gamma');
check(said[#said]:find('Testing 1 addon, 5 s each: about 48 s', 1, true) ~= nil, '/xp addons 5 gamma: one addon, its time: ' .. said[#said]);
cmd('/xiperf addons stop');
-- the DLL not loaded: there but refused (an antivirus), or missing (not extracted), each said so a player can act
local realload = package.loaded.ffi.load;
package.loaded.ffi.load = function () error('access denied'); end
dofile('addon/xiperf.lua');
local dllname = ('xiperf-%s.dll'):format(addon.version);
local df = io.open(tmp .. '/' .. dllname, 'w'); df:write('x'); df:close();
cb['load']();
check(said[#said]:find(dllname .. ' could not be loaded', 1, true) ~= nil and said[#said]:find('antivirus', 1, true) ~= nil,
      'the DLL there but refused: the antivirus said: ' .. said[#said]);
os.remove(tmp .. '/' .. dllname);
dofile('addon/xiperf.lua'); cb['load']();
check(said[#said]:find(dllname .. ' is missing', 1, true) ~= nil and said[#said]:find('release zip', 1, true) ~= nil,
      'the DLL missing: extracting the zip said: ' .. said[#said]);
package.loaded.ffi.load = realload;
os.execute('rm -rf ' .. tmp);
print = function (...) io.write(table.concat({ ... }, ' '), '\n'); end
print(('test_addons.lua: %d checks, %d failed'):format(checks, fails));
os.exit(fails == 0 and 0 or 1);
