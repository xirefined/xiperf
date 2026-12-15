-- xiperf's Windower 4 build with a stand-in Windower and a stand-in DLL module (luajit tests/test_windower.lua, from
-- the project folder): the real windower/xiperf/xiperf.lua and addon/xiperf_core.lua loaded with ffi taken away (as
-- Windower's Lua has none); the DLL found by package.loadlib; load, frames, the commands, the report, older DLLs
-- removed, the addon test's lua load and unload, unload.
package.loaded.ffi, package.preload.ffi = nil, function () error('no ffi on Windower') end
package.path = './windower/xiperf/?.lua;./addon/?.lua;' .. package.path
local fails, checks = 0, 0;
local function check(ok, what) checks = checks + 1; if (not ok) then fails = fails + 1; io.write('FAIL ' .. what .. '\n'); end end

local tmp = os.tmpname(); os.remove(tmp); os.execute('mkdir -p ' .. tmp .. '/addons/xiperf ' .. tmp .. '/scripts');
local addon_dir = tmp .. '/addons/xiperf/';
for _, n in ipairs({ 'xiperf-2.30-windower.dll', 'xiperf-2.1.dll', 'other.dll' }) do local f = io.open(addon_dir .. n, 'w'); f:write('x'); f:close(); end
local sf = io.open(tmp .. '/scripts/init.txt', 'w'); sf:write('lua load alpha\nlua l xiperf\n// a comment\nlua load beta\n'); sf:close();
local real_open, real_remove = io.open, os.remove;
io.open = function (p, m) return real_open((p:gsub('\\', '/')), m); end
os.remove = function (p) return real_remove((p:gsub('\\', '/'))); end
local function exists(n) local f = real_open(addon_dir .. n, 'r'); if (f) then f:close(); end return f ~= nil; end

-- the DLL as its Lua module: each switch's calls noted; the clock and CPU time moved by the test
local clock, cpu = 0, 0;
local calls, on = {}, {};
local waiting, held = nil, false;   -- (a switch a task waits on, and whether its frame is held back)
local N = setmetatable({
    now = function () return clock; end, thread_ms = function () return cpu; end,
    profile_busy = function () return 0; end, long_frames = function () return 0; end,
    profile = function (p)   -- (0: started; its file written at once, with the frames line the DLL writes)
        local f = io.open(p, 'w');
        f:write('xiperf profile\n\nframes: 120, 59.8 fps; median 16.70 ms, 95% 17.10, 99% 18.00, max 33.40; over 20 ms 1, over 25 1, over 33 1, over 50 0\n');
        f:close();
        return 0;
    end,
    mac = function () return 0; end, env = function () return 'Windows 10, test'; end, sbguard_unseen = function () return ''; end,
    draw_distance = function () return 1.5, 2.0; end,
    -- (the switch a task waits on, as the module's: made once held is false)
    collect = function () if (waiting == nil or held) then return false; end local r = waiting; waiting = nil; return true, r; end,
}, { __index = function (_, k)
    if (k == 'unload_later') then return nil; end   -- (not in Windower's module: its unload_now hands the switches to the next frame)
    if (k == 'unload_now') then return function () calls[#calls + 1] = k; return 1; end; end
    if (k:find('_stats$') or k == 'stats') then
        return function (n) local t = {}; for i = 0, (n or 10) - 1 do t[i] = 0; end if (k == 'texpool_stats') then t[0] = on.texpool and 1 or 0; t[1] = 7; end return t; end;
    end
    return function (v) calls[#calls + 1] = k; if (type(v) == 'boolean') then on[k] = v; end return 1; end;
end });

-- Windower
local events, said, sent, loadlib_path = {}, {}, {}, nil;
_addon = {};
windower = {
    addon_path = addon_dir, windower_path = tmp .. '/',
    register_event = function (ev, fn) events[ev] = fn; end,
    add_to_chat = function (_, m) said[#said + 1] = m; end,
    send_command = function (c) sent[#sent + 1] = c; end,
    get_dir = function () local t = {}; for _, n in ipairs({ 'xiperf-2.30-windower.dll', 'xiperf-2.1.dll', 'other.dll', 'xiperf-2.35-windower.dll', 'xiperf.lua' }) do t[#t + 1] = n; end return t; end,
};
package.loadlib = function (p, fn) loadlib_path = p; check(fn == 'luaopen_xiperf', 'the module opened by luaopen_xiperf'); return function () return N; end; end
local function said_has(p) for _, m in ipairs(said) do if (m:find(p, 1, true)) then return true; end end return false; end
-- (a command: taken at the event, made at the next frame, in its turn)
local function cmd(...) said = {}; events['addon command'](...); clock = clock + 1 / 60; cpu = cpu + 4; events.prerender(); end

dofile('windower/xiperf/xiperf.lua');
check(_addon.name == 'xiperf' and _addon.commands[2] == 'xp', 'loads: name and the //xp command');
local af = real_open('addon/xiperf.lua', 'rb'); local at = af:read('*a'); af:close();
check(at:match("addon.version%s*=%s*'([^']+)'") == _addon.version, 'the version is the Ashita file\'s (' .. _addon.version .. ')');
-- the device not made yet and the game's CPU table not filled (a startup script loading xiperf early): those two
-- switches wait, and are tried again at later frames
local ready = false;
rawset(N, 'texpool', function (v) calls[#calls + 1] = 'texpool'; if (not ready) then return 0; end on.texpool = v; return 1; end);
rawset(N, 'sse', function (v) calls[#calls + 1] = 'sse'; if (not ready) then return -2; end on.sse = v; return 1; end);
events.load();
check(next(on) == nil, 'nothing switched in the load event: at the first frame (Windower holds the game while it loads)');
local function frames(n) for _ = 1, n do clock = clock + 1 / 60; cpu = cpu + 4; events.prerender(); end end
frames(1);
check(loadlib_path ~= nil and loadlib_path:find('xiperf%-' .. _addon.version:gsub('%.', '%%.') .. '%-windower%.dll$') ~= nil, 'the Windower DLL loaded by its versioned name (' .. tostring(loadlib_path) .. ')');
check(not exists('xiperf-2.30-windower.dll') and not exists('xiperf-2.1.dll') and exists('other.dll'), 'older builds\' DLLs removed, others kept');
check(on.sbguard == true and on.glare == true and on.vb == true and on.net == true and on.texpool == nil and on.sse == nil, 'every fix on at the first frame but the two not ready');
check(#said == 1 and said[1] == '[xiperf] ' .. _addon.version .. ' on. //xp help for commands.',
      'load: one line, even with two switches still waiting for the game: ' .. table.concat(said, ' | '));
frames(30);
check(on.texpool == nil and not said_has('on now'), 'not ready: no change, nothing more said');
ready = true;
said = {};
frames(120);
check(on.texpool == true and on.sse == true and #said == 0, 'ready: both on at the next try, nothing said (the load said on)');
rawset(N, 'texpool', nil); rawset(N, 'sse', nil);

-- frames: 60 a second
frames(120);
local fc = 0; for _, c in ipairs(calls) do if (c == 'frame') then fc = fc + 1; end end
check(fc == 271, 'each frame told to the DLL (' .. fc .. ')');
cmd('status');
check((said_has('60 fps. Slowest') or said_has('61 fps. Slowest')) and said_has('On: ') and #said <= 6 and not said_has('reuse textures: on'),
      'status: the frame rate and the fixes, at most 6 lines (' .. table.concat(said, ' | ') .. ')');
check(said[1] ~= nil and said[1]:find('^%[xiperf%] ' .. _addon.version:gsub('%.', '%%.') .. ', loaded at %d%d:%d%d%.$') ~= nil,
      'status: the build and when it loaded, first (' .. tostring(said[1]) .. ')');
cmd('status', 'all');
check(said[1]:find(', loaded at ', 1, true) ~= nil and said_has('reuse textures: on, 7 made'), 'status all: the first line, then each fix\'s counters');
cmd('glare', 'off');
check(on.glare == false and said_has('the game\'s way'), 'glare off');
cmd('glare');
check(said_has('Light glare: off. Type //xp glare on or off.'), 'glare alone: says what it is, with Windower\'s //xp');
cmd('glare', 'maybe');
check(said_has('takes on or off'), 'glare maybe: refused');
cmd('glare', 'on');
-- a switch whose frame does not come: nothing here waits; the command goes on once the switch is made, the next after it
rawset(N, 'glare', function (v) calls[#calls + 1] = 'glare'; on.glare = v; waiting = 1; return coroutine.yield(); end);
held = true;
cmd('glare', 'off');
events['addon command']('glare', 'on');
frames(5);
check(on.glare == false and not said_has('the game\'s way'), 'a switch waiting for its frame: not answered yet, the next command waits its turn');
held = false; said = {};
frames(1);
rawset(N, 'glare', nil);
frames(2);
check(said_has('the game\'s way') and on.glare == true, 'its frame came: answered, then the next command made');
cmd('reuse', 'off');
local cf = real_open(addon_dir .. 'xiperf.cfg', 'r'); local ct = cf and cf:read('*a') or ''; if (cf) then cf:close(); end
check(on.texpool == false and ct:find('reuse=off', 1, true), 'reuse off: remembered in xiperf.cfg');
cmd('reuse', 'on');
cmd('off');
check(on.glare == false and on.texpool == false and on.uncompressed == false and said_has('xiperf off'), 'off: every fix off');
cmd('on');
check(on.glare == true and on.texpool == true and said_has('xiperf on'), 'on: back');
cmd('sample', '80');
check(said_has('Stall log: frames over 80 ms'), 'sample 80');
cmd('profile', '2');
check(said_has('Profiling the game for 2 s'), 'profile 2');
frames(150);
check(#said == 2 and said_has('Profile done: 59.8 fps, median frame 16.70 ms, the worst 33.40 ms. In full: profile_'),
      'the profile done, said in the chat in one line (no window on Windower): ' .. table.concat(said, ' | '));
cmd('mark', 'my', 'label');
local mf = real_open(addon_dir .. 'marks.log', 'r'); local mt = mf and mf:read('*a') or ''; if (mf) then mf:close(); end
check(mt:find('my label', 1, true) and mt:find('world=1.5', 1, true), 'mark: the label and the draw distance in marks.log');
cmd('report');
local rf = real_open(addon_dir .. 'report.txt', 'r'); local rt = rf and rf:read('*a') or ''; if (rf) then rf:close(); end
check(rt:find('Windower 4', 1, true) and rt:find('reuse: on', 1, true) and rt:find('Windows 10, test', 1, true), 'report: written, with each fix and the PC');
check(said_has('report.txt'), 'report: where it is said');

-- the addon test: init.txt's addons (xiperf left out), unloaded and loaded back with //lua
cmd('addons', '3');
check(said_has('Testing 2 addons'), 'addons: alpha and beta from init.txt (' .. tostring(said[1]) .. ')');
frames(60 * 80);   -- (2 addons, 3 pairs of 3 s with and without, and the settling: about 72 s)
local un, ld = 0, 0;
for _, c in ipairs(sent) do if (c == 'lua unload alpha' or c == 'lua unload beta') then un = un + 1; elseif (c == 'lua load alpha' or c == 'lua load beta') then ld = ld + 1; end end
check(un == 6 and ld == 6, ('each unloaded and loaded back three times (%d, %d)'):format(un, ld));
check(said_has('Addon test done'), 'the addon test done');
cmd('bench', 'stop');
check(said_has('not running'), 'bench stop with none: said so');
cmd('bogus');
check(#said == 1 and said_has('"bogus" isn\'t a command. //xp takes on, off, status'), 'an unknown command: one line, the list, with Windower\'s //xp');
cmd('help');
check(#said == 1 and said_has('//xp takes on, off, status, report, priority') and said_has('//xp glare off') and said_has('Every command is in the README\'s Commands.'),
      'help: the main commands in one line, and where the rest are');
cmd();
check(said[1] ~= nil and said[1]:find(', loaded at ', 1, true) ~= nil and said_has('On: '), '//xp alone: the status (' .. table.concat(said, ' | ') .. ')');

calls = {};
events.unload();
check(calls[#calls] == 'unload_now' and #calls == 1 and on.texpool == true,
      'unload: every fix handed to the DLL, off at its next frame (unload_now), nothing switched here');

io.write(('test_windower.lua: %d checks, %d failed\n'):format(checks, fails));
os.exit(fails == 0 and 0 or 1);
