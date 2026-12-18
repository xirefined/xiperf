--[[
* xiperf - performance fixes for FFXI, each a byte-checked patch to the game's own code on its main thread:
* a faster DXT texture encoder and bump-map generator and no compression (shorter
* freezes when zones, other players' gear and NPCs load), no waiting on the GPU for the light glare and the model
* vertex buffer, and textures reused instead of made anew (fewer small hitches walking). Also records where the game
* is stuck during long frames (stalls.log in this folder) and profiles whole frames.
* Loads xiperf-<version>.dll from this addon's folder (versioned: a running game keeps the old DLL loaded; older
* ones are removed at load). Source and releases: https://github.com/xirefined/xiperf (MIT licence).
*
* Every command also answers to /xp (e.g. /xp, /xp profile).
*
*   /xiperf                the settings window (xiperf_ui.lua): each fix on or off, a live readout, a profile
*   /xiperf status         status in the chat log: the build running and when it loaded, the frame rate, which
*                           fixes are on and off, the priority and the stall log, what isn't working
*   /xiperf status all     the same first line, then everything for a diagnosis: blocks encoded, address space,
*                           what each fix has done, which thread the stall log samples (the report has it too)
*   /xiperf help           the main commands in one line (an unknown word says it too)
*   /xiperf report         what a bug report needs (versions, which Direct3D 8, each fix's state; no paths or
*                           names) to report.txt and the clipboard
*   /xiperf off | on       all of xiperf off (every fix and the stall log: the game as without it; what is
*                           remembered is not changed) / back as it was (2.31; before, only the encoder)
*   /xiperf encoder off | on   the game's own texture encoder / xiperf's faster one (and bump maps)
*   A switch with no on or off after it says whether it is on; anything else after it is refused. A number a
*                           command takes that is out of its range is brought in, and the answer says so.
*   /xiperf compression off | on   (remembered in xiperf.cfg; off by default)
*                           off: no texture compression for textures created from now on (sharper, shorter
*                           loading freezes, 4x the memory per texture; FFXI is 32-bit: watch the address
*                           space); on: the game compresses them (xiperf's faster encoder; fewer small hitches)
*   /xiperf reuse off | on  (remembered; on by default) textures the game lets go of kept and handed back when it
*                           makes one of the same kind, instead of made anew
*   /xiperf priority [normal | above | high]   (remembered; above normal by default) the game's CPU priority: above
*                           normal runs it before other programs, high before much of Windows too (for playing)
*   /xiperf x87 [auto | off | exact | fast]   (remembered; auto by default: exact on a Mac, off elsewhere) the game's x87
*                           code run as SSE2, which a Mac runs many times faster; fast holds values as floats
*   /xiperf blocks off | on   (remembered; on by default) the state-block guard: what the game's state blocks save
*                           (textures, vertex and index buffers) held until the block is deleted, so a block applied
*                           later never binds freed memory (DXVK's d3d8 keeps plain pointers: a crash, 2026-10-29)
*   /xiperf glare off | on the light glare read back the game's way (waiting for the GPU) / without waiting
*   /xiperf buffers off | on   the model vertex buffer locked the game's way (waiting for the GPU) / without waiting
*   /xiperf sse off | on   characters skinned with the game's x87 code / its own SSE code (the default), which its
*                           2000s CPU detection only picks on Intel CPUs (not remembered)
*   /xiperf pads off | on  the gamepad set in the game's settings looked for again every 91 frames while it is
*                           missing, as the game does (a hitch of about 0.1 s each time) / only when Windows says a
*                           device came or went (the default; not remembered)
*   /xiperf login off | on   after a character is picked, the game's black screen held in 60-frame steps before it
*                           logs in, as the game does / logging in as soon as its fade is done (the default; not
*                           remembered)
*   /xiperf net off | on   the network adapters' table (the Network window's numbers) asked of Windows each time /
*                           from a copy refreshed twice a second off the game's thread (the default; not remembered)
*   /xiperf sample [ms] | off
*                           log frames longer than ms (50 at load; without a number, the last one set) to
*                           stalls.log (moved to stalls.old.log past 1 MB), or stop
*   /xiperf profile [s]    where the game's time goes and how even the frames are, over s seconds (default 30), to profile_<time>.txt
*   /xiperf addons [s] [names]   what each addon costs the game's thread: for each addon in turn, three pairs of s
*                           seconds with it and s without it (default 5; settling 2 s after unloading, 3 s after
*                           loading back); the median CPU time per frame saved without it, and the pairs' spread. The addons: those
*                           loaded now (else those your startup script loads: scripts\xi.txt, or script=<file> in
*                           xiperf.cfg), or the names given; xiperf itself is never unloaded. Unloading xiperf stops it.
*                           Stand still somewhere busy while it runs. /xiperf addons stop: stop (the one out loaded back).
*   /xiperf bench [s] | stop   the fixes on against off in the same scene, every 5 s in turn for s seconds (60):
*                           frame rate, 1% low, worst, hitches and the game thread's time a frame of each, to
*                           bench_<time>.txt
*   /xiperf mark <label>   a timestamped label (and the draw distances) in marks.log, for setting sweeps
*   /xiperf update [on|off|now]   the check for a newer release on GitHub (xiupdate.lua, the suite's: once a day, a
*                           line in the chat when there is one; nothing is downloaded)
*
* This file is Ashita's: the DLL loaded, Ashita's events, the settings window. The addon itself is xiperf_core.lua
* (the same on Windower), calling the DLL through xiperf_native.lua.
--]]

addon.name      = 'xiperf';
addon.author    = 'xirefined';
addon.version   = '2.50';
addon.desc      = 'Performance fixes for FFXI: faster texture loading, no waiting on the GPU, textures reused, a stall sampler and a profiler.';
addon.link      = 'https://github.com/xirefined/xiperf';

require 'common';
local chat   = require 'chat';
local imgui  = require 'imgui';
local ui     = require 'xiperf_ui';
local native = require 'xiperf_native';
local core   = require 'xiperf_core';
local update = require 'xiupdate';   -- (the suite's update notice: a newer release on GitHub said once in game)
local report = require 'xireport';   -- (the suite's bug report: /xp report)

local dir = addon.path:gsub('[\\/]+$', '');
local function say(msg) print(chat.header(addon.name):append(chat.message(msg))); end

-- Ashita's part: the addons loaded (its addon manager), else those the startup script loads (its /addon load lines:
-- script= in xiperf.cfg, else xi.txt, else default.txt); loading and unloading one; the folder's files
local host = { name = 'ashita', version = addon.version, dir = dir, say = say, note = report.note, cmd = '/xp',
               dll_name = ('xiperf-%s.dll'):format(addon.version), list_hint = 'Type /addon list to see them.', settings_hint = '/xp for settings.' };
function host.addons_loaded()
    local out, seen = {}, {};
    local ok = pcall(function ()
        local am = AddonManager;               -- (a global of Ashita's own, not one of AshitaCore's)
        for i = 0, am:Count() do   -- (0- or 1-based: both read, each name once)
            local n = am:Get(i);
            if (type(n) == 'string' and n ~= '' and n:lower() ~= 'xiperf' and not seen[n:lower()]) then out[#out + 1] = n; seen[n:lower()] = true; end
        end
    end);
    return ok and out or {};
end
function host.script_addons(c)
    local base = AshitaCore:GetInstallPath():gsub('[\\/]+$', '');
    for _, s in ipairs(c.script ~= nil and { c.script } or { 'xi.txt', 'default.txt' }) do
        local out, seen = {}, {};
        local f = io.open(base .. '\\scripts\\' .. s, 'r');
        if (f ~= nil) then
            for line in f:lines() do
                local n = line:match('^%s*/addon%s+load%s+([%w_%-]+)');
                if (n ~= nil and n:lower() ~= 'xiperf' and not seen[n:lower()]) then out[#out + 1] = n; seen[n:lower()] = true; end
            end
            f:close();
            if (#out > 0) then return out, 'scripts\\' .. s; end
        end
    end
    return {}, 'scripts\\' .. (c.script or 'xi.txt');
end
function host.addon(verb, name) AshitaCore:GetChatManager():QueueCommand(-1, ('/addon %s %s'):format(verb, name)); end
function host.old_dlls()
    local ok, files = pcall(function () return ashita.fs.get_dir(dir, 'xiperf.*\\.dll', false); end);
    return (ok and type(files) == 'table') and files or {};
end
function host.report(lines) return report.run({ name = 'xiperf', version = addon.version, dir = dir, lines = lines }); end

local A = nil;   -- (the addon, once its DLL is loaded)
local NV = nil;  -- (its DLL's functions)

-- Everything that switches a fix is made on the thread that draws (d3d_present). Ashita runs load, unload and
-- commands on the thread the command came on, while another thread draws (a profile, 2026-11-30: 42716 asking, 35420
-- drawing), and a switch patches the game's code or hooks the device's vtables. So the fixes go on at the first frame,
-- commands wait for the next one, and the unload is handed to the DLL (it stays loaded), which makes it at its next
-- Present.
local started = false;   -- (A.load made, at the first frame)
local queued = {};       -- (commands waiting for the next frame: { args, line })

ashita.events.register('load', 'load_cb', function ()
    update.start('xirefined/xiperf');
    local N, err = native.load(dir .. '\\' .. host.dll_name);
    if (N == nil) then   -- (what a player can do about it: the file missing, or there and refused by Windows)
        local f = io.open(dir .. '\\' .. host.dll_name, 'rb');
        if (f == nil) then
            say(host.dll_name .. ' is missing. Extract the whole release zip into the Ashita folder, then type /addon reload xiperf.');
        else
            f:close();
            say(host.dll_name .. ' couldn\'t be loaded: ' .. tostring(err) .. '. If your antivirus blocked it, allow it, then type /addon reload xiperf.');
        end
        return;
    end
    A = core.new(host, N);
    NV = N;
end);

ashita.events.register('unload', 'unload_cb', function ()
    if (A ~= nil and started) then A.unload(true); end
end);

local ui_env = nil;   -- (made once, the addon there)
ashita.events.register('d3d_present', 'present_cb', function ()
    update.step();
    if (A == nil) then return; end
    if (not started) then
        started = true;
        NV.unload_settle();   -- (a reload: the old unload, if its frame has not come yet, made first)
        A.load();
    end
    if (#queued > 0) then
        local q = queued; queued = {};
        for _, c in ipairs(q) do
            if (not A.command(c[1], c[2])) then ui.open[1] = not ui.open[1]; end
        end
    end
    A.frame(ui.open[1]);
    ui_env = ui_env or { st = A.st, known = A.known, aside = A.aside, act = A.ui_act, live = A.live, prof = A.prof, at = A.at, bench = A.bench, version = addon.version };
    ui.render(imgui, ui_env);
end);

ashita.events.register('command', 'command_cb', function (e)
    local args = e.command:args();
    if (#args == 0) then return; end
    local cmd = args[1]:lower();
    -- (an addon about to be loaded: the x87 conversion reads what it will look for in the game's code first)
    if (cmd == '/addon' and NV ~= nil and args[3] ~= nil and ((args[2] or ''):lower() == 'load' or args[2]:lower() == 'reload')) then NV.x87_addon(args[3]); end
    if (cmd ~= '/xiperf' and cmd ~= '/xp') then return; end
    e.blocked = true;
    local a2 = (args[2] or ''):lower();
    if (update.command({ a2, args[3] and (args[3] or ''):lower() }, say)) then return; end   -- '/xp update [on|off|now]' (works without the DLL)
    if (A == nil) then say('Not running: its DLL didn\'t load. Type /addon reload xiperf.'); return; end
    queued[#queued + 1] = { args, e.command };   -- (made at the next frame, on the thread that draws)
end);
