--[[
* xiperf - performance fixes for FFXI, each a byte-checked patch to the game's own code on its main thread
* (it was fastdxt until 2.0): a faster DXT texture encoder and bump-map generator and no compression (shorter
* freezes when zones, other players' gear and NPCs load), and no waiting on the GPU for its light glare (towns
* full of lamps). Also records where the game is stuck during long frames (stalls.log in this folder) and
* profiles whole frames.
* Loads xiperf-<version>.dll from this addon's folder (versioned: a running game keeps the old DLL loaded; older
* ones are removed at load). Source: https://github.com/petreman/xiperf.
*
*   /xiperf                status: blocks encoded, time spent, address space, long frames logged
*   /xiperf off | on       remove / put back the faster encoder
*   /xiperf compression off | on   (remembered in xiperf.cfg; off by default)
*                           off: no texture compression for textures created from now on (sharper, shorter
*                           loading freezes, 4x the memory per texture; FFXI is 32-bit: watch the address
*                           space); on: the game compresses them (xiperf's faster encoder; fewer small hitches)
*   /xiperf mark <label>   a timestamped label (and the draw distances) in marks.log, for setting sweeps
*   /xiperf sample <ms> | off
*                           log frames longer than <ms> (default 50) to stalls.log, or stop
*   /xiperf glare off | on the light glare read back the game's way (waiting for the GPU) / without waiting
*   /xiperf profile [s]    where the game's time goes and how even the frames are, over s seconds (default 30), to profile_<time>.txt
--]]

addon.name      = 'xiperf';
addon.author    = 'petreman';
addon.version   = '2.4';
addon.desc      = 'Performance fixes for FFXI: faster texture loading, no waiting on the GPU for light glare, a stall sampler and a profiler.';
addon.link      = '';

require 'common';
local chat = require 'chat';
local ffi  = require 'ffi';

ffi.cdef[[
    int xiperf_install(void* base);
    int xiperf_uninstall(void);
    int xiperf_uncompressed(void* base, int on);
    void xiperf_stats(double* out);
    void xiperf_frame(void);
    int xiperf_sampler_start(const char* logPath, int thresholdMs);
    void xiperf_sampler_stop(void);
    int xiperf_long_frames(void);
    int xiperf_glare(void* base, int on);
    void xiperf_glare_stats(double* out);
    int xiperf_profile(const char* path, int ms, void* dev);
]]

local lib = nil;
local dir = addon.path:gsub('[\\/]+$', '');
local log = dir .. '\\stalls.log';
local cfg = dir .. '\\xiperf.cfg';

-- Texture compression, kept across reloads and restarts (off unless turned on). Before 2.3 the file said
-- uncompressed=0 for compression on.
local function want_compression()
    local f = io.open(cfg, 'r');
    if (f == nil) then return false; end
    local t = f:read('*a') or '';
    f:close();
    return t:find('compression=on', 1, true) ~= nil or t:find('uncompressed=0', 1, true) ~= nil;
end
local function save_compression(on)
    local f = io.open(cfg, 'w');
    if (f ~= nil) then f:write(on and 'compression=on\n' or 'compression=off\n'); f:close(); end
end

local function say(msg) print(chat.header(addon.name):append(chat.message(msg))); end

-- The game's world / entity draw-distance multipliers (what Ashita's drawdistance addon writes; 1.0 at start).
local function draw_distance()
    local p = ashita.memory.find('FFXiMain.dll', 0, '8BC1487408D80D', 0, 0);
    if (p == 0) then return nil, nil; end
    return ashita.memory.read_float(ashita.memory.read_uint32(p + 0x07)), ashita.memory.read_float(ashita.memory.read_uint32(p + 0x0F));
end

-- `/xiperf mark <label>`: a timestamped label in marks.log, so frame captures can be matched to settings.
local function mark(label)
    local w, e = draw_distance();
    local line = ('%s\t%s\tworld=%s\tentity=%s\n'):fmt(os.date('%Y-%m-%d %H:%M:%S'), label, tostring(w), tostring(e));
    local f = io.open(dir .. '\\marks.log', 'a');
    if (f ~= nil) then f:write(line); f:close(); end
    say(('marked "%s" (world draw distance %s, entity %s)'):fmt(label, tostring(w), tostring(e)));
end

local function status()
    local s = ffi.new('double[10]');
    lib.xiperf_stats(s);
    say(('encoder %s, compression %s; blocks DXT1 %d, DXT3 %d, DXT5 %d in %.1f ms; bump maps %d texels in %.1f ms; address space %.0f of %.0f MB; long frames logged %d')
        :fmt(s[4] == 1 and 'ON' or 'off', s[7] == 1 and 'off' or 'ON', s[0], s[1], s[2], s[3], s[8], s[9], s[5], s[6], lib.xiperf_long_frames()));
    local g = ffi.new('double[6]');
    lib.xiperf_glare_stats(g);
    say(('light glare without waiting %s: %d read last frame, %d in all, %d new lights%s'):fmt(g[0] == 1 and 'ON' or 'off', g[1], g[2], g[5],
        g[3] ~= 0 and (' (last passed on: reason %d, formats %d)'):fmt(g[3], g[4]) or ''));
end

-- Older builds' DLLs (xiperf.dll, xiperf-<x.y>.dll): one the game still has loaded fails to delete, harmlessly.
local function remove_old_dlls()
    os.remove(dir .. '\\xiperf.dll');
    local major = tonumber(addon.version:match('^(%d+)')) or 1;
    for a = 1, major do
        for b = 0, 99 do
            local v = ('%d.%d'):fmt(a, b);
            if (v ~= addon.version) then os.remove(('%s\\xiperf-%s.dll'):fmt(dir, v)); end
        end
    end
end

ashita.events.register('load', 'load_cb', function ()
    local name = ('xiperf-%s.dll'):fmt(addon.version);
    local ok, l = pcall(ffi.load, dir .. '\\' .. name);
    if (not ok) then say('could not load ' .. name .. ': ' .. tostring(l)); return; end
    remove_old_dlls();
    lib = l;
    local r = lib.xiperf_install(nil);
    if (r == 1) then say('faster texture encoder on.');
    elseif (r == 0) then say('this FFXiMain.dll is not the build xiperf knows; nothing changed.');
    else say('could not patch (a thread was inside the encoder); try /xiperf on.'); end
    if (not want_compression()) then
        if (lib.xiperf_uncompressed(nil, 1) == 1) then say('texture compression off (textures created from now on). /xiperf compression on to change.'); end
    end
    if (lib.xiperf_sampler_start(log, 50) == 1) then say('logging frames over 50 ms to ' .. log); end
    if (lib.xiperf_glare(nil, 1) == 1) then say('light glare read without waiting for the GPU.'); end
end);

ashita.events.register('unload', 'unload_cb', function ()
    if (lib ~= nil) then
        lib.xiperf_sampler_stop();
        lib.xiperf_uncompressed(nil, 0);
        lib.xiperf_glare(nil, 0);
        lib.xiperf_uninstall();   -- the DLL stays loaded (pinned), so this is safe even if it fails
    end
end);

ashita.events.register('d3d_present', 'present_cb', function ()
    if (lib ~= nil) then lib.xiperf_frame(); end   -- frame boundaries for the stall sampler
end);

ashita.events.register('command', 'command_cb', function (e)
    local args = e.command:args();
    if (#args == 0 or args[1]:lower() ~= '/xiperf') then return; end
    e.blocked = true;
    if (lib == nil) then say('xiperf\'s DLL is not loaded.'); return; end
    local a2 = (args[2] or ''):lower();
    if (a2 == 'off') then say(lib.xiperf_uninstall() == 1 and 'encoder off (the game\'s own again).' or 'could not undo; try again.');
    elseif (a2 == 'on') then say(lib.xiperf_install(nil) == 1 and 'encoder on.' or 'could not patch.');
    elseif (a2 == 'compression') then
        local on = (args[3] or ''):lower() == 'on';
        local r = lib.xiperf_uncompressed(nil, on and 0 or 1);
        if (r == 1) then
            save_compression(on);
            say('texture compression ' .. (on and 'on' or 'off') .. ' for textures created from now on (remembered)');
        elseif (r == 0) then say('this FFXiMain.dll is not the build xiperf knows; nothing changed.');
        else say('could not patch right now; try again.'); end
    elseif (a2 == 'glare') then
        local on = (args[3] or 'on'):lower() ~= 'off';
        local r = lib.xiperf_glare(nil, on and 1 or 0);
        if (r == 1) then say(on and 'light glare read without waiting for the GPU.' or 'light glare read the game\'s way (waiting for the GPU).');
        else say('this FFXiMain.dll is not the build xiperf knows; nothing changed.'); end
    elseif (a2 == 'profile') then
        local secs = math.max(1, math.min(60, tonumber(args[3] or '') or 30));
        local p = ('%s\\profile_%s.txt'):fmt(dir, os.date('%Y%m%d_%H%M%S'));
        if (lib.xiperf_profile(p, secs * 1000, ffi.cast('void*', AshitaCore:GetDirect3DDevice())) == 0) then say(('profiling the game for %d s, to %s'):fmt(secs, p));
        else say('a profile is already running.'); end
    elseif (a2 == 'mark') then
        local label = e.command:match('^%S+%s+%S+%s+(.+)$') or 'unnamed';
        mark(label);
    elseif (a2 == 'sample') then
        lib.xiperf_sampler_stop();
        local ms = tonumber(args[3] or '');
        if ((args[3] or ''):lower() == 'off') then say('stall sampler off.');
        elseif (lib.xiperf_sampler_start(log, ms or 50) == 1) then say(('logging frames over %d ms to %s'):fmt(ms or 50, log)); end
    else status(); end
end);
