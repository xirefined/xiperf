--[[
* fastdxt - replaces FFXI's slow software DXT texture encoder (D3DX8, on the game's main thread)
* with a faster one, and its bump-map generator with an exact faster copy, to shorten the freezes when
* zones, other players' gear and NPCs load. Also records where the game is stuck during long frames
* (stalls.log in this folder).
* Loads fastdxt-<version>.dll from this addon's folder (versioned: a running game keeps the old DLL loaded; older
* ones are removed at load). Source: the fastdxt project (xiperf now).
*
*   /fastdxt                status: blocks encoded, time spent, address space, long frames logged
*   /fastdxt off | on       remove / put back the faster encoder
*   /fastdxt uncompressed on | off   (remembered in fastdxt.cfg; on by default)
*                           no compression at all for textures created from now on (fastest,
*                           4x the memory per texture; FFXI is 32-bit: watch the address space)
*   /fastdxt mark <label>   a timestamped label (and the draw distances) in marks.log, for setting sweeps
*   /fastdxt sample <ms> | off
*                           log frames longer than <ms> (default 50) to stalls.log, or stop
--]]

addon.name      = 'fastdxt';
addon.author    = 'petreman';
addon.version   = '1.7';
addon.desc      = 'Faster DXT texture encoding for FFXI (shorter loading freezes), and a stall sampler.';
addon.link      = '';

require 'common';
local chat = require 'chat';
local ffi  = require 'ffi';

ffi.cdef[[
    int fastdxt_install(void* base);
    int fastdxt_uninstall(void);
    int fastdxt_uncompressed(void* base, int on);
    void fastdxt_stats(double* out);
    void fastdxt_frame(void);
    int fastdxt_sampler_start(const char* logPath, int thresholdMs);
    void fastdxt_sampler_stop(void);
    int fastdxt_long_frames(void);
]]

local lib = nil;
local dir = addon.path:gsub('[\\/]+$', '');
local log = dir .. '\\stalls.log';
local cfg = dir .. '\\fastdxt.cfg';

-- The no-compression choice, kept across reloads and restarts (on unless turned off).
local function want_uncompressed()
    local f = io.open(cfg, 'r');
    if (f == nil) then return true; end
    local t = f:read('*a') or '';
    f:close();
    return not t:find('uncompressed=0', 1, true);
end
local function save_uncompressed(on)
    local f = io.open(cfg, 'w');
    if (f ~= nil) then f:write(on and 'uncompressed=1\n' or 'uncompressed=0\n'); f:close(); end
end

local function say(msg) print(chat.header(addon.name):append(chat.message(msg))); end

-- The game's world / entity draw-distance multipliers (what Ashita's drawdistance addon writes; 1.0 at start).
local function draw_distance()
    local p = ashita.memory.find('FFXiMain.dll', 0, '8BC1487408D80D', 0, 0);
    if (p == 0) then return nil, nil; end
    return ashita.memory.read_float(ashita.memory.read_uint32(p + 0x07)), ashita.memory.read_float(ashita.memory.read_uint32(p + 0x0F));
end

-- `/fastdxt mark <label>`: a timestamped label in marks.log, so frame captures can be matched to settings.
local function mark(label)
    local w, e = draw_distance();
    local line = ('%s\t%s\tworld=%s\tentity=%s\n'):fmt(os.date('%Y-%m-%d %H:%M:%S'), label, tostring(w), tostring(e));
    local f = io.open(dir .. '\\marks.log', 'a');
    if (f ~= nil) then f:write(line); f:close(); end
    say(('marked "%s" (world draw distance %s, entity %s)'):fmt(label, tostring(w), tostring(e)));
end

local function status()
    local s = ffi.new('double[10]');
    lib.fastdxt_stats(s);
    say(('encoder %s, no-compression %s; blocks DXT1 %d, DXT3 %d, DXT5 %d in %.1f ms; bump maps %d texels in %.1f ms; address space %.0f of %.0f MB; long frames logged %d')
        :fmt(s[4] == 1 and 'ON' or 'off', s[7] == 1 and 'ON' or 'off', s[0], s[1], s[2], s[3], s[8], s[9], s[5], s[6], lib.fastdxt_long_frames()));
end

-- Older builds' DLLs (fastdxt.dll, fastdxt-<x.y>.dll): one the game still has loaded fails to delete, harmlessly.
local function remove_old_dlls()
    os.remove(dir .. '\\fastdxt.dll');
    local major = tonumber(addon.version:match('^(%d+)')) or 1;
    for a = 1, major do
        for b = 0, 99 do
            local v = ('%d.%d'):fmt(a, b);
            if (v ~= addon.version) then os.remove(('%s\\fastdxt-%s.dll'):fmt(dir, v)); end
        end
    end
end

ashita.events.register('load', 'load_cb', function ()
    local name = ('fastdxt-%s.dll'):fmt(addon.version);
    local ok, l = pcall(ffi.load, dir .. '\\' .. name);
    if (not ok) then say('could not load ' .. name .. ': ' .. tostring(l)); return; end
    remove_old_dlls();
    lib = l;
    local r = lib.fastdxt_install(nil);
    if (r == 1) then say('faster texture encoder on.');
    elseif (r == 0) then say('this FFXiMain.dll is not the build fastdxt knows; nothing changed.');
    else say('could not patch (a thread was inside the encoder); try /fastdxt on.'); end
    if (want_uncompressed()) then
        if (lib.fastdxt_uncompressed(nil, 1) == 1) then say('no compression ON (textures created from now on). /fastdxt uncompressed off to change.'); end
    end
    if (lib.fastdxt_sampler_start(log, 50) == 1) then say('logging frames over 50 ms to ' .. log); end
end);

ashita.events.register('unload', 'unload_cb', function ()
    if (lib ~= nil) then
        lib.fastdxt_sampler_stop();
        lib.fastdxt_uncompressed(nil, 0);
        lib.fastdxt_uninstall();   -- the DLL stays loaded (pinned), so this is safe even if it fails
    end
end);

ashita.events.register('d3d_present', 'present_cb', function ()
    if (lib ~= nil) then lib.fastdxt_frame(); end   -- frame boundaries for the stall sampler
end);

ashita.events.register('command', 'command_cb', function (e)
    local args = e.command:args();
    if (#args == 0 or args[1]:lower() ~= '/fastdxt') then return; end
    e.blocked = true;
    if (lib == nil) then say('fastdxt\'s DLL is not loaded.'); return; end
    local a2 = (args[2] or ''):lower();
    if (a2 == 'off') then say(lib.fastdxt_uninstall() == 1 and 'encoder off (the game\'s own again).' or 'could not undo; try again.');
    elseif (a2 == 'on') then say(lib.fastdxt_install(nil) == 1 and 'encoder on.' or 'could not patch.');
    elseif (a2 == 'uncompressed') then
        local on = (args[3] or ''):lower() == 'on';
        local r = lib.fastdxt_uncompressed(nil, on and 1 or 0);
        if (r == 1) then
            save_uncompressed(on);
            say('no compression ' .. (on and 'ON for textures created from now on' or 'off') .. ' (remembered)');
        elseif (r == 0) then say('this FFXiMain.dll is not the build fastdxt knows; nothing changed.');
        else say('could not patch right now; try again.'); end
    elseif (a2 == 'mark') then
        local label = e.command:match('^%S+%s+%S+%s+(.+)$') or 'unnamed';
        mark(label);
    elseif (a2 == 'sample') then
        lib.fastdxt_sampler_stop();
        local ms = tonumber(args[3] or '');
        if ((args[3] or ''):lower() == 'off') then say('stall sampler off.');
        elseif (lib.fastdxt_sampler_start(log, ms or 50) == 1) then say(('logging frames over %d ms to %s'):fmt(ms or 50, log)); end
    else status(); end
end);
