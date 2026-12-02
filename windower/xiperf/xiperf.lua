--[[
* xiperf for Windower 4 - performance fixes for FFXI, each a byte-checked patch to the game's own code on its main
* thread: a faster DXT texture encoder and bump-map generator and no compression (shorter freezes when zones, other
* players' gear and NPCs load), no waiting on the GPU for the light glare and the model vertex buffer, textures reused
* instead of made anew. Also a stall log, a profile and a benchmark. The same addon as on Ashita (xiperf_core.lua);
* this file is Windower's: the DLL (xiperf-<version>-windower.dll, a Lua module: Windower's Lua has no ffi) loaded,
* Windower's events and commands. Windower has no settings window: every switch is a command.
*
*   //xp status                 the build running and when it loaded; what each fix has done; the frame rate
*                               and the worst frame
*   //xp report                 what a bug report needs, in report.txt in this folder
*   //xp off | on               every fix off (the game as without xiperf) / back as it was
*   //xp priority [normal | above | high]   the game's CPU priority (remembered; above normal by default)
*   //xp encoder | compression | reuse | blocks | glare | buffers | sse | net | pads [on | off]   each fix
*   //xp sample [ms] | off      the stall log (stalls.log)
*   //xp profile [s]            where the game's time goes, to profile_<time>.txt
*   //xp bench [s] | stop       the fixes on against off, to bench_<time>.txt
*   //xp addons [s] [names]     what each addon costs (named, or those Windower\scripts\init.txt loads)
*   //xp mark <label>           a label in marks.log
--]]

_addon.name     = 'xiperf';
_addon.author   = 'petreman';
_addon.version  = '2.50';
_addon.commands = { 'xiperf', 'xp' };

package.path = windower.addon_path .. '?.lua;' .. package.path;
local core = require('xiperf_core');

local dir = (windower.addon_path:gsub('[\\/]+$', ''));
local function say(msg) windower.add_to_chat(207, '[xiperf] ' .. msg); end

local host = { name = 'windower', version = _addon.version, dir = dir, say = say, cmd = '//xp',
               dll_name = ('xiperf-%s-windower.dll'):format(_addon.version), list_hint = 'Windower\\scripts\\init.txt',
               settings_hint = '//xp status for what each does.' };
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
    if (f == nil) then return 'Could not write report.txt.'; end
    f:write(('xiperf %s on Windower 4\n%s\n'):format(_addon.version, N_env and N_env() or ''));
    for _, l in ipairs(lines) do f:write(l, '\n'); end
    f:close();
    return 'What a bug report needs is in Windower\\addons\\xiperf\\report.txt (no names in it). Attach it to the issue.';
end

local A = nil;   -- (the addon, once its DLL is loaded)
-- Every switch is made on the thread that draws, at the game's next frame, while this Lua waits (src/windower/
-- lua_module.c); never on Windower's own thread. A switch the game draws no frame for in 5 seconds (or with no device
-- found) is not made, and the module raises "no frame" (or "no device"): said here (a command: type it again; the
-- start: reload); a frame's own work waits for the next frame.
local starting = false;   -- (the fixes not switched on yet: the first frame does it)
local function no_frame(err) return type(err) == 'string' and (err:find('no frame', 1, true) or err:find('no device', 1, true)) ~= nil; end
local function guarded(f, ...)   -- (false and the error: a call not made for want of a frame; other errors raised as they were)
    local ok, err = pcall(f, ...);
    if (ok) then return true; end
    if (not no_frame(err)) then error(err, 0); end
    return false, err;
end

windower.register_event('load', function ()
    local path = windower.addon_path .. host.dll_name;
    local open, err = package.loadlib(path, 'luaopen_xiperf');
    if (open == nil) then
        local f = io.open(path, 'rb');
        if (f == nil) then
            say(host.dll_name .. ' is missing. Extract the whole release zip into the Windower folder (it puts the DLL in addons\\xiperf, beside xiperf.lua), then //lua reload xiperf.');
        else
            f:close();
            say(host.dll_name .. ' could not be loaded (' .. tostring(err) .. '). If your antivirus quarantined or blocked it, allow it, then //lua reload xiperf.');
        end
        return;
    end
    local N = open();
    N_env = N.env;
    A = core.new(host, N);
    A.load(true);   -- (the fixes switched on at the first frame: Windower holds the game while this event runs)
    starting = true;
end);

windower.register_event('unload', function ()
    if (A ~= nil) then A.unload(); end
end);

windower.register_event('prerender', function ()
    if (A == nil) then return; end
    local ok, err = guarded(A.frame, false);
    if (starting) then
        starting = false;
        if (not ok) then
            say(err:find('no device', 1, true) and 'Could not finish starting: the game\'s graphics device was not found (a game update may have moved it). //lua reload xiperf at the title screen.'
                or 'Could not finish starting: the game drew no frame for 5 seconds. //lua reload xiperf.');
        end
    end
end);

windower.register_event('addon command', function (...)
    local args = { 'xp', ... };
    if (A == nil) then say('xiperf\'s DLL is not loaded.'); return; end
    local ok, done = pcall(A.command, args, table.concat(args, ' '));
    if (not ok) then
        if (not no_frame(done)) then error(done, 0); end
        say('The game drew no frame for 5 seconds, so that was not done (or only in part). Type it again.');
        return;
    end
    if (not done) then
        say('//xp status | report | on | off | priority [normal|above|high] | encoder | compression | reuse | blocks | glare | buffers | sse | net | pads [on|off] | sample [ms] | profile [s] | bench [s] | addons [s] [names] | mark <label>');
    end
end);
