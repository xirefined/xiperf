--[[
* xiperf for Windower 4 - performance fixes for FFXI, each a byte-checked patch to the game's own code on its main
* thread: a faster DXT texture encoder and bump-map generator and no compression (shorter freezes when zones, other
* players' gear and NPCs load), no waiting on the GPU for the light glare and the model vertex buffer, textures reused
* instead of made anew. Also a stall log, a profile and a benchmark. The same addon as on Ashita (xiperf_core.lua);
* this file is Windower's: the DLL (xiperf-<version>-windower.dll, a Lua module: Windower's Lua has no ffi) loaded,
* Windower's events and commands. Windower has no settings window: every switch is a command.
*
*   //xp, //xp status           the build running and when it loaded; the frame rate and the slowest frame; which
*                               fixes are on; what isn't working
*   //xp status all             the same first line, then each fix's counters and the threads sampled
*   //xp help                   the main commands in one line
*   //xp report                 what a bug report needs, in report.txt in this folder
*   //xp off | on               every fix off (the game as without xiperf) / back as it was
*   //xp priority [normal | above | high]   the game's CPU priority (remembered; above normal by default)
*   //xp encoder | compression | reuse | blocks | glare | buffers | sse | skin | shadows | net | pads | events | login [on | off]   each fix
*   //xp sample [ms] | off      the stall log (stalls.log)
*   //xp profile [s]            where the game's time goes, to profile_<time>.txt
*   //xp bench [s] | stop       the fixes on against off, to bench_<time>.txt
*   //xp x87 [auto | off | exact | fast]   the game's x87 code run as SSE2, for Macs (remembered; auto: on a Mac only)
*   //xp addons [s] [names]     what each addon costs (named, or those Windower\scripts\init.txt loads)
*   //xp mark <label>           a label in marks.log
--]]

_addon.name     = 'xiperf';
_addon.author   = 'xirefined';
_addon.version  = '2.50';
_addon.commands = { 'xiperf', 'xp' };

package.path = windower.addon_path .. '?.lua;' .. package.path;
local core = require('xiperf_core');

local dir = (windower.addon_path:gsub('[\\/]+$', ''));
local function say(msg) windower.add_to_chat(207, '[xiperf] ' .. msg); end

local host = { name = 'windower', version = _addon.version, dir = dir, say = say, cmd = '//xp',
               dll_name = ('xiperf-%s-windower.dll'):format(_addon.version), list_hint = 'Name one that scripts\\init.txt loads.',
               settings_hint = '//xp help for commands.' };
-- (Windower cannot list the addons loaded: the addon test takes names, or those init.txt loads)
function host.addons_loaded() return {}; end
function host.script_addons(c)
    local s = c.script or 'init.txt';
    local f = io.open(windower.windower_path .. 'scripts\\' .. s, 'r');
    local out, seen = {}, {};
    if (f ~= nil) then
        for line in f:lines() do
            local n = line:match('^%s*/?/?lua%s+l[oad]*%s+([%w_%-]+)');
            if (n ~= nil and n:lower() ~= 'xiperf' and not seen[n:lower()]) then out[#out + 1] = n; seen[n:lower()] = true; end
        end
        f:close();
    end
    return out, 'scripts\\' .. s;
end
function host.addon(verb, name) windower.send_command(('lua %s %s'):format(verb, name)); end
function host.old_dlls() return windower.get_dir(windower.addon_path) or {}; end
local N_env = nil;   -- (the DLL's environment line, once it is loaded: for the report)
function host.report(lines)
    local p = dir .. '\\report.txt';
    local f = io.open(p, 'w');
    if (f == nil) then return 'Couldn\'t write report.txt.'; end
    f:write(('xiperf %s on Windower 4\n%s\n'):format(_addon.version, N_env and N_env() or ''));
    for _, l in ipairs(lines) do f:write(l, '\n'); end
    f:close();
    return 'Report saved to addons\\xiperf\\report.txt, with no names in it. Attach it to a GitHub issue.';
end

local A = nil;   -- (the addon, once its DLL is loaded)
-- Every switch is posted to the thread that draws and made at the game's next frame (src/windower/lua_module.c), never
-- on Windower's own thread, and this Lua never waits for it: Windower's render thread may itself be waiting for this
-- thread to take an event, and a wait held both until it ran out (frames of exactly 5 s at zone changes, 2026-12-01).
-- So xiperf's work runs as tasks, one at a time, in the order they came: each frame's own (the start at the first) and
-- each command. A task is a coroutine: a switch whose result it needs suspends it (the module yields), and it goes on
-- at a later prerender once the switch is made (N.collect). With no frame, a task simply waits.
local N = nil;
local function pack(...) return { n = select('#', ...), ... }; end
local tasks, cur, framed = {}, nil, false;   -- (waiting, running or suspended, a frame's own queued)
local function add(f, ...) tasks[#tasks + 1] = { f = f, args = pack(...) }; end
local function run_tasks()
    for _ = 1, 16 do                         -- (a few a frame: each goes on until it waits on a switch, or is done)
        local r;
        if (cur == nil) then
            local t = table.remove(tasks, 1);
            if (t == nil) then return; end
            cur = coroutine.create(t.f);
            r = pack(coroutine.resume(cur, unpack(t.args, 1, t.args.n)));
        else
            local got = pack(N.collect());
            if (not got[1]) then return; end -- (the switch it waits on not made yet: the next frame)
            r = pack(coroutine.resume(cur, unpack(got, 2, got.n)));
        end
        if (not r[1]) then cur = nil; error(r[2], 0); end
        if (coroutine.status(cur) == 'dead') then cur = nil; else return; end   -- (suspended: it waits on a switch)
    end
end

windower.register_event('load', function ()
    local path = windower.addon_path .. host.dll_name;
    local open, err = package.loadlib(path, 'luaopen_xiperf');
    if (open == nil) then
        local f = io.open(path, 'rb');
        if (f == nil) then
            say(host.dll_name .. ' is missing. Extract the whole release zip into the Windower folder, then type //lua reload xiperf.');
        else
            f:close();
            say(host.dll_name .. ' couldn\'t be loaded: ' .. tostring(err) .. '. If your antivirus blocked it, allow it, then type //lua reload xiperf.');
        end
        return;
    end
    N = open();
    N_env = N.env;
    A = core.new(host, N);
    A.load(true);   -- (the fixes switched on at the first frame: Windower holds the game while this event runs)
end);

windower.register_event('unload', function ()
    tasks = {}; cur = nil;
    if (A ~= nil) then A.unload(); end   -- (every switch off at the next frame: posted, nothing waits)
end);

windower.register_event('prerender', function ()
    if (A == nil) then return; end
    if (not framed) then framed = true; add(function () framed = false; A.frame(false); end); end
    run_tasks();
end);

windower.register_event('addon command', function (...)
    local args = { 'xp', ... };
    if (A == nil) then say('Not running: its DLL didn\'t load. Type //lua reload xiperf.'); return; end
    add(function ()                          -- (made at the next frame, in its turn)
        if (A.command(args, table.concat(args, ' '))) then return; end
        A.status(false);   -- (//xp alone: the status, as every addon of the suite on Windower)
    end);
end);
