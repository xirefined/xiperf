--[[
* xiperf - performance fixes for FFXI, each a byte-checked patch to the game's own code on its main thread
* (it was fastdxt until 2.0): a faster DXT texture encoder and bump-map generator and no compression (shorter
* freezes when zones, other players' gear and NPCs load), no waiting on the GPU for the light glare and the model
* vertex buffer, and textures reused instead of made anew (fewer small hitches walking). Also records where the game
* is stuck during long frames (stalls.log in this folder) and profiles whole frames.
* Loads xiperf-<version>.dll from this addon's folder (versioned: a running game keeps the old DLL loaded; older
* ones are removed at load). Source and releases: https://github.com/petreman/xiperf (MIT licence).
*
* Every command also answers to /xp (e.g. /xp, /xp profile).
*
*   /xiperf                the settings window (xiperf_ui.lua): each fix on or off, a live readout, a profile
*   /xiperf status         status in the chat log: blocks encoded, address space, what each fix has done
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
*   /xiperf blocks off | on   (remembered; on by default) the state-block guard: what the game's state blocks save
*                           (textures, vertex and index buffers) held until the block is deleted, so a block applied
*                           later never binds freed memory (DXVK's d3d8 keeps plain pointers: a crash, 2026-10-29)
*   /xiperf glare off | on the light glare read back the game's way (waiting for the GPU) / without waiting
*   /xiperf buffers off | on   the model vertex buffer locked the game's way (waiting for the GPU) / without waiting
*   /xiperf sse off | on   characters skinned with the game's x87 code / its own SSE code (the default), which its
*                           2000s CPU detection only picks on Intel CPUs (not remembered)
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
--]]

addon.name      = 'xiperf';
addon.author    = 'petreman';
addon.version   = '2.34';
addon.desc      = 'Performance fixes for FFXI: faster texture loading, no waiting on the GPU, textures reused, a stall sampler and a profiler.';
addon.link      = 'https://github.com/petreman/xiperf';

require 'common';
local chat  = require 'chat';
local ffi   = require 'ffi';
local imgui = require 'imgui';
local ui    = require 'xiperf_ui';
local update = require 'xiupdate';   -- (the suite's update notice: a newer release on GitHub said once in game)
local report = require 'xireport';   -- (the suite's bug report: /xp report)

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
    int xiperf_profile_busy(void);
    void xiperf_profile_unhook(void);
    int xiperf_texpool(void* dev, int on);
    void xiperf_texpool_stats(double* out);
    int xiperf_sbguard(void* dev, int on);
    void xiperf_sbguard_stats(double* out);
    int xiperf_sbguard_unseen(char* out, int n);
    int xiperf_vb(void* base, int on);
    void xiperf_vb_stats(double* out);
    int xiperf_sse(void* base, int on);
    void xiperf_sse_stats(double* out);
    int xiperf_net(int on);
    int xiperf_env(char* out, int n);
    void xiperf_net_stats(double* out);
    double xiperf_thread_ms(void);
    int QueryPerformanceCounter(int64_t* t);
    int QueryPerformanceFrequency(int64_t* f);
]]

local lib = nil;
local dir = addon.path:gsub('[\\/]+$', '');
local log = dir .. '\\stalls.log';
local cfg = dir .. '\\xiperf.cfg';

-- The remembered choices (xiperf.cfg, one key=value a line): texture compression (off unless turned on; before 2.3
-- the file said uncompressed=0 for compression on), texture reuse and the state-block guard (on unless turned off),
-- and the startup script the
-- addon test reads when Ashita cannot list the addons loaded (script=<file in scripts\>, xi.txt then default.txt
-- unless set; written by hand).
local function read_cfg()
    local f = io.open(cfg, 'r');
    local t = '';
    if (f ~= nil) then t = f:read('*a') or ''; f:close(); end
    return {
        compression = t:find('compression=on', 1, true) ~= nil or t:find('uncompressed=0', 1, true) ~= nil,
        reuse = t:find('reuse=off', 1, true) == nil,
        blocks = t:find('blocks=off', 1, true) == nil,
        script = t:match('script=([^\r\n]+)'),
    };
end
local function save_cfg(c)
    local f = io.open(cfg, 'w');
    if (f ~= nil) then
        f:write(('compression=%s\nreuse=%s\nblocks=%s\n'):fmt(c.compression and 'on' or 'off', c.reuse and 'on' or 'off',
            c.blocks and 'on' or 'off'));
        if (c.script ~= nil) then f:write(('script=%s\n'):fmt(c.script)); end
        f:close();
    end
end
local function device() return ffi.cast('void*', AshitaCore:GetDirect3DDevice()); end

local function say(msg) print(chat.header(addon.name):append(chat.message(msg))); end

-- What is on now (st), and which fixes did not find their code in this FFXiMain.dll (known[key] == false).
local st = { sample_ms = 50 };
local known = {};
local why = {};   -- (what each fix that did not take said: for the report)
local NOT_KNOWN = 'its code was not found in this FFXiMain.dll (a game update changed it); nothing changed.';
local function nope(key, msg) known[key] = false; why[key] = msg; report.note(key .. ': ' .. msg); return msg; end
-- A number a command was given, as a whole number within lo..hi: the default when none was given; nil and what to say
-- when it is not a number; else the value and a note when it was brought within range ('' if not).
local function number_arg(a, def, lo, hi, unit)
    if (a == nil or a == '') then return def, ''; end
    local v = tonumber(a);
    if (v == nil) then return nil, ('"%s" is not a number.'):fmt(a); end
    v = math.floor(v);
    if (v < lo) then return lo, (' (%d %s is the least)'):fmt(lo, unit); end
    if (v > hi) then return hi, (' (%d %s is the most)'):fmt(hi, unit); end
    return v, '';
end
local function plural(n, word) return ('%d %s%s'):fmt(n, word, n == 1 and '' or 's'); end

-- The actions, shared by the commands and the window: each turns a fix on or off and returns what it says.
local act = {};
local at, bench = { running = false }, { running = false };   -- (the addon test, the benchmark)
function act.encoder(on)
    local r = on and lib.xiperf_install(nil) or lib.xiperf_uninstall();
    if (on and r == 0) then return nope('encoder', NOT_KNOWN); end
    if (r ~= 1) then return on and 'could not patch (a thread was inside the encoder); try again.' or 'could not undo; try again.'; end
    st.encoder = on;
    return on and 'Faster texture encoder on.' or 'Faster texture encoder off (the game\'s own).';
end
function act.compression(on, nosave)   -- (nosave: /xp off, which does not change what is remembered)
    local r = lib.xiperf_uncompressed(nil, on and 0 or 1);
    if (r == 0) then return nope('compression', NOT_KNOWN); end
    if (r ~= 1) then return 'could not patch right now; try again.'; end
    st.compression = on;
    if (nosave) then return ''; end
    local c = read_cfg(); c.compression = on; save_cfg(c);
    return ('Texture compression %s for textures made from now on (remembered).'):fmt(on and 'on' or 'off');
end
function act.reuse(on, nosave)
    if (lib.xiperf_texpool(device(), on and 1 or 0) ~= 1) then return 'no Direct3D device yet; nothing changed.'; end
    st.reuse = on;
    if (nosave) then return ''; end
    local c = read_cfg(); c.reuse = on; save_cfg(c);
    return on and 'Textures reused instead of made anew (remembered).' or 'Textures made anew each time, as the game does (remembered).';
end
function act.blocks(on, nosave)
    if (lib.xiperf_sbguard(device(), on and 1 or 0) ~= 1) then return 'no Direct3D device yet; nothing changed.'; end
    st.blocks = on;
    if (nosave) then return ''; end
    local c = read_cfg(); c.blocks = on; save_cfg(c);
    return on and 'State blocks hold what they saved (remembered).' or 'State blocks keep only what the graphics driver keeps, as without xiperf (remembered).';
end
function act.glare(on)
    if (lib.xiperf_glare(nil, on and 1 or 0) ~= 1) then return nope('glare', NOT_KNOWN); end
    st.glare = on;
    return on and 'Light glare read without waiting for the GPU.' or 'Light glare read the game\'s way (waiting for the GPU).';
end
function act.buffers(on)
    if (lib.xiperf_vb(nil, on and 1 or 0) ~= 1) then return nope('buffers', NOT_KNOWN); end
    st.buffers = on;
    return on and 'Model buffers locked without waiting for the GPU.' or 'Model buffers locked the game\'s way (waiting for the GPU).';
end
function act.sse(on)
    local r = lib.xiperf_sse(nil, on and 1 or 0);
    if (r == 0) then return nope('sse', NOT_KNOWN); end
    if (r == -1) then return nope('sse', 'This CPU has no SSE; nothing changed.'); end
    st.sse = on;
    return on and 'Characters skinned with the game\'s own SSE code.' or 'Characters skinned with the game\'s x87 code (as on AMD CPUs).';
end
function act.net(on)
    if (lib.xiperf_net(on and 1 or 0) ~= 1) then return nope('net', 'Windows\' GetIfTable cannot be hooked here; nothing changed.'); end
    st.net = on;
    return on and 'Network numbers from a copy refreshed twice a second.' or 'Network numbers asked of Windows each time, as the game does.';
end
-- `/xiperf report`: what a bug report needs, saved to report.txt and put on the clipboard: the PC's part (the
-- versions, the game's build, Windows or Wine, the CPU, which Direct3D 8) from the suite's xireport.lua, which takes
-- paths and names out; xiperf's own: each fix's state and what each has done.
local FIXES = { 'encoder', 'compression', 'reuse', 'blocks', 'glare', 'buffers', 'sse', 'net' };
function act.report()
    local s = ffi.new('double[10]');
    lib.xiperf_stats(s);
    local lines = {};
    for _, k in ipairs(FIXES) do
        local state = known[k] == false and ('did not take: ' .. (why[k] or '?')) or (st[k] and 'on' or 'off');
        lines[#lines + 1] = ('%s: %s'):fmt(k, state);
    end
    lines[#lines + 1] = ('address space: %.0f of %.0f MB; long frames: %d'):fmt(s[5], s[6], lib.xiperf_long_frames());
    -- what each fix has done so far (a test can see it worked: texture reuse kept and handed some back)
    local t = ffi.new('double[10]');
    lib.xiperf_texpool_stats(t);
    lines[#lines + 1] = ('reuse counts: %d made, %d handed back, %d kept, %d let go of, %d kept now (%.1f of %.0f MB%s), %d not the game\'s')
        :fmt(t[1], t[2], t[3], t[4], t[5], t[6], t[8], t[9] == 1 and ', none while the address space is low' or '', t[7]);
    local b = ffi.new('double[12]');
    lib.xiperf_sbguard_stats(b);
    lines[#lines + 1] = ('blocks counts: %d blocks, %d objects held now, %d references taken, %d slots read back from the device, %d slots not known')
        :fmt(b[1], b[2], b[3], b[4], b[5]);
    local ub = ffi.new('char[160]');
    lib.xiperf_sbguard_unseen(ub, 160);
    lines[#lines + 1] = ('blocks made: %d with all state, %d other kinds, %d recorded, %d deleted; applied: %d never seen made (tokens %s), %d seen but not known')
        :fmt(b[6], b[7], b[8], b[9], b[10], ffi.string(ub) ~= '' and ffi.string(ub) or 'none', b[11]);
    local g = ffi.new('double[6]');
    lib.xiperf_glare_stats(g);
    lines[#lines + 1] = ('glare counts: %d lights read in all, %d new lights'):fmt(g[2], g[5]);
    local v = ffi.new('double[5]');
    lib.xiperf_vb_stats(v);
    lines[#lines + 1] = ('buffers counts: %d locks, %d without waiting'):fmt(v[1], v[2]);
    lines[#lines + 1] = ('encoder counts: blocks DXT1 %d, DXT3 %d, DXT5 %d; bump maps %d texels'):fmt(s[0], s[1], s[2], s[8]);
    return report.run({ name = 'xiperf', version = addon.version, dir = dir, lines = lines });
end
function act.sampler(on, ms)
    lib.xiperf_sampler_stop();
    st.sampler = false;
    if (not on) then return 'Stall log off.'; end
    local note;
    ms, note = number_arg(ms ~= nil and tostring(ms) or nil, st.sample_ms or 50, 5, 10000, 'ms');
    if (ms == nil) then return note; end
    if (lib.xiperf_sampler_start(log, ms) ~= 1) then return 'could not start the stall log.'; end
    st.sampler = true; st.sample_ms = ms;
    return ('Logging frames over %d ms to stalls.log%s.'):fmt(ms, note);
end

-- The profile: started here, its summary read from its file once the DLL says it is done.
local prof = { running = false };
local qf = ffi.new('int64_t[1]'); ffi.C.QueryPerformanceFrequency(qf);
local qt = ffi.new('int64_t[1]');
local function now() ffi.C.QueryPerformanceCounter(qt); return tonumber(qt[0]) / tonumber(qf[0]); end
function prof.left() return (prof.ends or 0) - now(); end
-- the report's headline lines
local function summarize(path)
    local f = io.open(path, 'r');
    if (f == nil) then return { 'The profile file could not be read.' }; end
    local out, mods = {}, 0;
    local inmods = false;
    for line in f:lines() do
        if (line:find('^frames:') or line:find('^textures made:') or line:find('^texture reuse') or line:find('^model buffer')
            or line:find('^light glare:') or line:find('^buffers:')) then
            out[#out + 1] = line;
        elseif (line:find('^slow frames %(')) then
            out[#out + 1] = (line:gsub(';.*$', ''));
        elseif (line:find('^by module')) then
            inmods = true; out[#out + 1] = 'Where the game\'s thread was:';
        elseif (inmods and mods < 4 and line:find('%%')) then
            out[#out + 1] = '  ' .. (line:gsub('^%s+', ''):gsub('%s+from:.*$', '')); mods = mods + 1;
        elseif (inmods and mods >= 4) then
            inmods = false;
        end
    end
    f:close();
    return out;
end
function act.profile(secs)
    local note;
    secs, note = number_arg(secs, 30, 1, 60, 's');
    if (secs == nil) then return note .. ' (/xp profile [seconds])'; end
    if (prof.running) then return 'A profile is already running.'; end
    if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
    local p = ('%s\\profile_%s.txt'):fmt(dir, os.date('%Y%m%d_%H%M%S'));
    if (lib.xiperf_profile(p, secs * 1000, device()) ~= 0) then return 'A profile is already running.'; end
    prof.running = true; prof.path = p; prof.ends = now() + secs;
    return ('Profiling the game for %d s%s, to %s.'):fmt(secs, note, p);
end

-- The addon test: what each addon costs the game's thread. For each addon, AT_PAIRS pairs of a short measure with it
-- and one right after without it, and the median of the pairs' differences (2.17 had a baseline at each end, 2.18 one
-- long pair an addon: in a busy spot the scene moved by more than most addons cost, from one 15 s to the next);
-- in each, the game thread's CPU time per frame (what the frame rate cap hides: with headroom the frame time stays at
-- the cap's), and the frame time. Driven from the Present callback, a phase at a time.
local AT_PAIRS = 3;
local function cm(c) AshitaCore:GetChatManager():QueueCommand(-1, c); end
-- the addons to test, xiperf left out: those Ashita has loaded now (its addon manager), else those the startup script
-- loads (its /addon load lines: script= in xiperf.cfg, else xi.txt, else default.txt). Returns them and where from.
local function loaded_addons()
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
local function script_addons()
    local base = AshitaCore:GetInstallPath():gsub('[\\/]+$', '');
    local c = read_cfg();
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
at.list = nil;
function at.names()
    if (at.list == nil) then
        at.list = loaded_addons(); at.source = 'loaded now';
        if (#at.list == 0) then at.list, at.source = script_addons(); end
    end
    return at.list;
end
function at.estimate(secs, n) return (n or #at.names()) * AT_PAIRS * (2 * secs + 6); end
function act.addons(secs, names)
    if (at.running) then return 'The addon test is already running (/xiperf addons stop).'; end
    if (bench.running or prof.running) then return 'Wait for the profile or the benchmark to finish first.'; end
    local note;
    secs, note = number_arg(secs, 5, 3, 60, 's');
    if (secs == nil) then return note; end
    local list = names or at.names();
    if (names ~= nil) then   -- (named: each must be one loaded, or in the startup script when Ashita cannot list them)
        local have, missing = {}, {};
        for _, n in ipairs(at.names()) do have[n:lower()] = true; end
        if (next(have) ~= nil) then
            for _, n in ipairs(names) do if (not have[n:lower()]) then missing[#missing + 1] = n; end end
        end
        if (#missing > 0) then
            return ('No loaded addon called %s (/addon list shows them).'):fmt(table.concat(missing, ', '));
        end
    end
    if (#list == 0) then return ('No addons to test: none in %s, and none named.'):fmt(at.source or 'the startup script'); end
    at.phases = {};
    for _, n in ipairs(list) do
        for c = 1, AT_PAIRS do
            at.phases[#at.phases + 1] = { kind = 'with', name = n, label = ('with %s (%d of %d)'):fmt(n, c, AT_PAIRS) };
            at.phases[#at.phases + 1] = { kind = 'without', name = n, label = ('without %s (%d of %d)'):fmt(n, c, AT_PAIRS) };
        end
    end
    at.secs = secs; at.idx = 0; at.running = true; at.results = nil; at.out = nil;
    at.ends_all = now() + at.estimate(secs, #list);
    at.next_phase();
    return ('Testing %s, %d s each%s: about %d s. Stand still somewhere busy.'):fmt(plural(#list, 'addon'), secs, note, at.estimate(secs, #list));
end
function at.next_phase()
    at.idx = at.idx + 1;
    local ph = at.phases[at.idx];
    if (ph == nil) then at.finish(); return; end
    if (ph.kind == 'without') then cm('/addon unload ' .. ph.name); end
    at.step = 'settle'; at.t_end = now() + (ph.kind == 'without' and 2 or 1);
end
function at.tick(t, dt)
    local ph = at.phases[at.idx];
    if (ph == nil) then return; end
    if (at.step == 'settle') then
        if (t >= at.t_end) then at.step = 'measure'; at.t_end = t + at.secs; at.n = 0; at.sum = 0; at.c0 = lib.xiperf_thread_ms(); end
    elseif (at.step == 'measure') then
        at.n = at.n + 1; at.sum = at.sum + dt;
        if (t >= at.t_end) then
            ph.cpu = (lib.xiperf_thread_ms() - at.c0) / math.max(1, at.n);
            ph.frame = at.sum / math.max(1, at.n);
            if (ph.kind == 'without') then cm('/addon load ' .. ph.name); at.step = 'back'; at.t_end = t + 3;
            else at.next_phase(); end
        end
    elseif (at.step == 'back') then
        if (t >= at.t_end) then at.next_phase(); end
    end
end
function at.stop()
    if (not at.running) then return 'The addon test is not running.'; end
    local ph = at.phases[at.idx];
    if (ph ~= nil and ph.kind == 'without' and at.step ~= 'back') then cm('/addon load ' .. ph.name); end
    at.running = false;
    return 'Addon test stopped' .. ((ph ~= nil and ph.kind == 'without') and (', ' .. ph.name .. ' loaded back.') or '.');
end
function at.finish()
    at.running = false;
    -- each addon: its pairs' differences (with - without), their median, and their spread
    local by, order = {}, {};
    for i = 1, #at.phases - 1, 2 do
        local w, wo = at.phases[i], at.phases[i + 1];
        if (w.cpu ~= nil and wo.cpu ~= nil) then
            local e = by[w.name];
            if (e == nil) then e = { name = w.name, d = {}, withs = {}, frames = {} }; by[w.name] = e; order[#order + 1] = e; end
            e.d[#e.d + 1] = w.cpu - wo.cpu; e.withs[#e.withs + 1] = w.cpu; e.frames[#e.frames + 1] = wo.frame;
        end
    end
    local function median(t) local c = {}; for i, v in ipairs(t) do c[i] = v; end table.sort(c); local n = #c;
        return n == 0 and 0 or (n % 2 == 1 and c[(n + 1) / 2] or (c[n / 2] + c[n / 2 + 1]) / 2); end
    local rows, base, nb = {}, 0, 0;
    for _, e in ipairs(order) do
        local lo, hi = math.huge, -math.huge;
        for _, v in ipairs(e.d) do lo = math.min(lo, v); hi = math.max(hi, v); end
        local w = median(e.withs);
        rows[#rows + 1] = { name = e.name, save = median(e.d), spread = (hi - lo) / 2, with = w, frame = median(e.frames), n = #e.d };
        base = base + w; nb = nb + 1;
    end
    base = nb > 0 and base / nb or 0;
    table.sort(rows, function (a, b) return a.save > b.save; end);
    local out = {
        ('The game thread\'s CPU time per frame with every addon: %.2f ms on average. Each addon: the median of %d pairs with and without it, +/- half their spread; a saving inside its +/- is noise.')
            :fmt(base, AT_PAIRS),
    };
    for _, r in ipairs(rows) do
        out[#out + 1] = ('%-14s %+.2f ms a frame +/- %.2f (%+.1f%%)  with it %.2f ms, frame without %.2f ms%s'):fmt(r.name, -r.save, r.spread,
            r.with > 0 and -100 * r.save / r.with or 0, r.with, r.frame, math.abs(r.save) > r.spread and '' or '  (noise)');
    end
    at.results = rows; at.out = out; at.base = base;
    local p = ('%s\\addons_%s.txt'):fmt(dir, os.date('%Y%m%d_%H%M%S'));
    local f = io.open(p, 'w');
    if (f ~= nil) then
        f:write('xiperf addon test: what the game thread saves per frame with each addon unloaded (negative: cheaper without it)\n');
        for _, l in ipairs(out) do f:write(l .. '\n'); end
        f:close();
    end
    at.path = p;
    say('addon test done (' .. p .. '):');
    for _, l in ipairs(out) do say(l); end
end
function at.status()
    if (not at.running) then return nil; end
    local ph = at.phases[at.idx];
    return ('%s (%d of %d), about %d s left'):fmt(ph and ph.label or '', at.idx, #at.phases, math.max(0, math.ceil(at.ends_all - now())));
end

-- `/xiperf bench [s]`: xiperf's fixes against the game's own way, in the same scene. Every BENCH_PHASE seconds all the
-- fixes that are on go off, or back on, in turn (the first second after each switch not counted), for s seconds (60
-- by default, a whole number of on-off pairs). Each half: its frames' average rate, median, 1% low (the 99th
-- percentile frame), worst, frames over 50 ms, and the game thread's CPU time per frame (what a frame-rate cap
-- hides). Compression is left as it is (it changes only textures made from then on). To bench_<time>.txt.
local BENCH_PHASE, BENCH_SETTLE = 5, 1;
local BENCH_FIXES = { 'encoder', 'reuse', 'glare', 'buffers', 'sse', 'net' };
function bench.set(on)
    for _, k in ipairs(bench.keep) do act[k](on, true); end   -- (not remembered: only for the benchmark)
    bench.on = on; bench.t0 = now(); bench.c0 = nil;
end
function act.bench(secs)
    if (bench.running) then return 'The benchmark is already running (/xiperf bench stop).'; end
    if (at.running or prof.running) then return 'Wait for the profile or the addon test to finish first.'; end
    local note;
    secs, note = number_arg(secs, 60, 20, 600, 's');
    if (secs == nil) then return note .. ' (/xp bench [seconds] or /xp bench stop)'; end
    secs = math.floor(secs / (2 * BENCH_PHASE) + 0.5) * 2 * BENCH_PHASE;
    local keep = {};
    for _, k in ipairs(BENCH_FIXES) do if (st[k] and known[k] ~= false) then keep[#keep + 1] = k; end end
    if (#keep == 0) then return 'No fixes are on to compare.'; end
    bench.keep = keep; bench.secs = secs; bench.ends = now() + secs; bench.out = nil;
    bench.half = { [true] = { ms = {}, cpu = 0, n = 0 }, [false] = { ms = {}, cpu = 0, n = 0 } };
    bench.running = true;
    bench.set(true);
    return ('Benchmark for %d s%s: %s on and off every %d s. Keep doing the same thing (standing in a busy town is best).')
        :fmt(secs, note, table.concat(keep, ', '), BENCH_PHASE);
end
function bench.left() return math.max(0, (bench.ends or 0) - now()); end
function bench.tick(t, dt)
    local h = bench.half[bench.on];
    if (t - bench.t0 >= BENCH_SETTLE) then
        if (bench.c0 == nil) then bench.c0 = lib.xiperf_thread_ms();
        else h.ms[#h.ms + 1] = dt; h.n = h.n + 1; end
    end
    if (t >= bench.ends or t - bench.t0 >= BENCH_PHASE) then
        if (bench.c0 ~= nil) then h.cpu = h.cpu + (lib.xiperf_thread_ms() - bench.c0); end
        if (t >= bench.ends) then bench.finish(); else bench.set(not bench.on); end
    end
end
function bench.stop()
    if (not bench.running) then return 'The benchmark is not running.'; end
    bench.running = false;
    bench.set(true);
    return 'Benchmark stopped; the fixes are on again.';
end
local function bench_stats(h)
    local c = {};
    for i, v in ipairs(h.ms) do c[i] = v; end
    table.sort(c);
    local n, sum = #c, 0;
    for _, v in ipairs(c) do sum = sum + v; end
    if (n == 0) then return nil; end
    local function pct(p) return c[math.max(1, math.min(n, math.ceil(p * n)))]; end
    local over = 0;
    for _, v in ipairs(c) do if (v > 50) then over = over + 1; end end
    return { n = n, fps = 1000 * n / sum, median = pct(0.5), low = 1000 / pct(0.99), worst = c[n], over = over, cpu = h.cpu / n };
end
function bench.finish()
    bench.running = false;
    bench.set(true);
    local on, off = bench_stats(bench.half[true]), bench_stats(bench.half[false]);
    local out = {};
    if (on == nil or off == nil) then
        out[1] = 'Too few frames to compare.';
    else
        local function row(name, s)
            return ('%-9s %6.1f fps  median %5.1f ms  1%% low %6.1f fps  worst %6.1f ms  over 50 ms: %d  game thread %5.2f ms a frame')
                :fmt(name, s.fps, s.median, s.low, s.worst, s.over, s.cpu);
        end
        out[#out + 1] = ('%d s, %d frames with xiperf\'s fixes on and %d with them off (%s).'):fmt(bench.secs, on.n, off.n, table.concat(bench.keep, ', '));
        out[#out + 1] = row('fixes on', on);
        out[#out + 1] = row('off', off);
        out[#out + 1] = ('With them on: %+.1f%% frame rate, %+.1f%% 1%% low, %+.2f ms game thread a frame.')
            :fmt(100 * (on.fps / off.fps - 1), 100 * (on.low / off.low - 1), on.cpu - off.cpu);
        if (on.fps > 0 and math.abs(on.fps - off.fps) / on.fps < 0.01) then
            out[#out + 1] = 'The frame rates are within 1%: the game is probably at a frame-rate cap. The game thread\'s time shows what is saved.';
        end
    end
    bench.out = out;
    local buf = ffi.new('char[1024]');
    lib.xiperf_env(buf, 1024);
    local p = ('%s\\bench_%s.txt'):fmt(dir, os.date('%Y%m%d_%H%M%S'));
    local f = io.open(p, 'w');
    if (f ~= nil) then
        f:write(('xiperf %s benchmark, %s\n%s\n'):fmt(addon.version, os.date('%Y-%m-%d %H:%M'), ffi.string(buf)));
        for _, l in ipairs(out) do f:write(l .. '\n'); end
        f:close();
    end
    bench.path = p;
    say('benchmark done (' .. p .. '):');
    for _, l in ipairs(out) do say(l); end
end

-- The live readout: frame times measured at each Present (a ring of the last FT_N: 5 s at up to 240 fps), and the
-- fixes' counts. Nothing is allocated per frame: the ring and the stats' buffers are made once.
local FT_N = 1200;
local ft_t, ft_ms, ft_i, ft_n = {}, {}, 0, 0;
local last_t = nil;
local lv = { s = ffi.new('double[10]'), g = ffi.new('double[6]'), tp = ffi.new('double[10]'), v = ffi.new('double[5]') };
local function live()
    local t = now();
    local n, worst = 0, 0;
    for k = 0, ft_n - 1 do
        local i = (ft_i - k - 1) % FT_N + 1;
        if (t - ft_t[i] > 5) then break; end
        if (ft_ms[i] > worst) then worst = ft_ms[i]; end
        if (t - ft_t[i] <= 1) then n = n + 1; end
    end
    lib.xiperf_stats(lv.s); lib.xiperf_glare_stats(lv.g); lib.xiperf_texpool_stats(lv.tp); lib.xiperf_vb_stats(lv.v);
    return { fps = n, worst = worst, lights = lv.g[1], reused = lv.tp[2], made = lv.tp[1], vb_fast = lv.v[2], vb_asked = lv.v[1],
             as_used = lv.s[5], as_total = lv.s[6] };
end

local function status()
    local s = ffi.new('double[10]');
    lib.xiperf_stats(s);
    say(('encoder %s, compression %s; blocks DXT1 %d, DXT3 %d, DXT5 %d in %.1f ms; bump maps %d texels in %.1f ms; address space %.0f of %.0f MB; long frames %d')
        :fmt(s[4] == 1 and 'ON' or 'off', s[7] == 1 and 'off' or 'ON', s[0], s[1], s[2], s[3], s[8], s[9], s[5], s[6], lib.xiperf_long_frames()));
    local g = ffi.new('double[6]');
    lib.xiperf_glare_stats(g);
    say(('light glare without waiting %s: %d read last frame, %d in all, %d new lights%s'):fmt(g[0] == 1 and 'ON' or 'off', g[1], g[2], g[5],
        g[3] ~= 0 and (' (last passed on: reason %d, formats %d)'):fmt(g[3], g[4]) or ''));
    local t = ffi.new('double[10]');
    lib.xiperf_texpool_stats(t);
    say(('texture reuse %s: %d made, %d handed back, %d kept, %d let go of; %d kept now (%.1f of %.0f MB%s); %d not the game\'s (passed through)')
        :fmt(t[0] == 1 and 'ON' or 'off', t[1], t[2], t[3], t[4], t[5], t[6], t[8], t[9] == 1 and ', none while the address space is low' or '', t[7]));
    local b = ffi.new('double[12]');
    lib.xiperf_sbguard_stats(b);
    say(('state-block guard %s: %d blocks, %d objects held now, %d references taken in all'):fmt(b[0] == 1 and 'ON' or 'off', b[1], b[2], b[3]));
    local v = ffi.new('double[5]');
    lib.xiperf_vb_stats(v);
    say(('model buffers without waiting %s: %d locks, %d without waiting'):fmt(v[0] == 1 and 'ON' or 'off', v[1], v[2]));
    local n = ffi.new('double[4]');
    lib.xiperf_net_stats(n);
    local x = ffi.new('double[2]');
    lib.xiperf_sse_stats(x);
    say(('SSE skinning %s%s'):fmt(x[0] == 1 and 'ON' or 'off', x[0] == 1 and (x[1] == 0 and ' (the game had not found SSE: an AMD CPU)' or ' (the game had found it too)') or ''));
    say(('network table from a copy %s: %d calls answered from it, %d asked of Windows, %d refreshes'):fmt(n[0] == 1 and 'ON' or 'off', n[1], n[2], n[3]));
end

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

-- Older builds' DLLs (xiperf.dll, xiperf-<x.y>.dll), found by listing the folder: one the game still has loaded
-- fails to delete, harmlessly.
local function remove_old_dlls()
    local mine = ('xiperf-%s.dll'):fmt(addon.version):lower();
    local ok, files = pcall(function () return ashita.fs.get_dir(dir, 'xiperf.*\\.dll', false); end);
    if (not ok or type(files) ~= 'table') then return; end
    for _, f in ipairs(files) do
        local name = (tostring(f):match('[^\\/]+$') or ''):lower();
        if (name ~= mine and (name == 'xiperf.dll' or name:match('^xiperf%-[%d%.]+%.dll$'))) then os.remove(dir .. '\\' .. name); end
    end
end

ashita.events.register('load', 'load_cb', function ()
    update.start('petreman/xiperf');
    local name = ('xiperf-%s.dll'):fmt(addon.version);
    local ok, l = pcall(ffi.load, dir .. '\\' .. name);
    if (not ok) then   -- (what a player can do about it: the file missing, or there and refused by Windows)
        local f = io.open(dir .. '\\' .. name, 'rb');
        if (f == nil) then
            say(name .. ' is missing. Extract the whole release zip over the addon folder (the DLL goes beside xiperf.lua), then /addon reload xiperf.');
        else
            f:close();
            say(name .. ' could not be loaded (' .. tostring(l) .. '). If your antivirus quarantined or blocked it, allow it, then /addon reload xiperf.');
        end
        return;
    end
    remove_old_dlls();
    lib = l;
    local c = read_cfg();
    local said = {};
    local function try(key, on, short)   -- (what did not take is said, on or off)
        local msg = act[key](on);
        if (st[key] == on) then said[#said + 1] = short; else say(short .. ': ' .. msg); end
    end
    if (c.blocks) then try('blocks', true, 'state-block guard'); else st.blocks = false; end   -- (first: before the game makes blocks)
    try('encoder', true, 'faster encoder');
    if (not c.compression) then
        try('compression', false, 'compression off');
        if (st.compression == nil) then st.compression = true; end   -- (not turned off: the game compresses as ever)
    else st.compression = true; end
    try('glare', true, 'light glare');
    try('buffers', true, 'model buffers');
    try('net', true, 'network table');
    try('sse', true, 'SSE skinning');
    if (c.reuse) then try('reuse', true, 'texture reuse'); else st.reuse = false; end
    act.sampler(true, 50);
    say(('on: %s; stall log over 50 ms. /xiperf for the settings.'):fmt(table.concat(said, ', ')));
end);

ashita.events.register('unload', 'unload_cb', function ()
    if (at.running) then at.stop(); end   -- (the addon out is loaded back)
    if (bench.running) then bench.stop(); end
    if (lib ~= nil) then
        lib.xiperf_sampler_stop();
        lib.xiperf_profile_unhook();  -- (a profile under way: its hooks out; its thread ends by itself)
        lib.xiperf_uncompressed(nil, 0);
        lib.xiperf_glare(nil, 0);
        lib.xiperf_texpool(nil, 0);
        lib.xiperf_sbguard(nil, 0);   -- (every reference held let go of)
        lib.xiperf_vb(nil, 0);
        lib.xiperf_net(0);
        lib.xiperf_sse(nil, 0);
        lib.xiperf_uninstall();   -- the DLL stays loaded (pinned), so this is safe even if it fails
    end
end);

local ui_env = { st = st, known = known, act = act, live = live, prof = prof, at = at, bench = bench, version = addon.version };   -- made once
ashita.events.register('d3d_present', 'present_cb', function ()
    update.step();
    if (lib == nil) then return; end
    lib.xiperf_frame();                            -- frame boundaries for the stall sampler and the profile
    local t = now();
    if (last_t ~= nil) then
        ft_i = ft_i % FT_N + 1; ft_t[ft_i] = t; ft_ms[ft_i] = (t - last_t) * 1000;
        if (ft_n < FT_N) then ft_n = ft_n + 1; end
        if (at.running) then at.tick(t, (t - last_t) * 1000); end
        if (bench.running) then bench.tick(t, (t - last_t) * 1000); end
    end
    last_t = t;
    if (prof.running and prof.left() <= 0 and lib.xiperf_profile_busy() == 0) then
        prof.running = false;
        prof.summary = summarize(prof.path);
        if (not ui.open[1]) then say('profile done: ' .. prof.path); end
    end
    ui.render(imgui, ui_env);
end);

-- `/xp off`: every fix off (the game as without xiperf: its own encoder, compression, its waits), the stall log too;
-- what is remembered is not changed. `/xp on` puts back what was on before (or every fix, after a reload).
local all_was = nil;
local ALL_GAME_WAY = { encoder = false, compression = true, reuse = false, blocks = false, glare = false, buffers = false, sse = false, net = false };
function act.all(on)
    if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
    if (not on) then
        if (all_was ~= nil) then return 'xiperf is off already (/xp on).'; end
        all_was = { sampler = st.sampler };
        for k, v in pairs(ALL_GAME_WAY) do
            all_was[k] = st[k];
            if (known[k] ~= false and st[k] ~= v) then act[k](v, true); end
        end
        if (st.sampler) then act.sampler(false); end
        return 'xiperf off: every fix off and the stall log stopped, the game as without it (/xp on puts them back).';
    end
    local was = all_was or {};
    all_was = nil;
    local c = read_cfg();
    for k, v in pairs(ALL_GAME_WAY) do
        local want = was[k];
        if (want == nil) then   -- (no /xp off before: what loading turns on)
            if (k == 'compression') then want = c.compression; elseif (k == 'reuse') then want = c.reuse;
            elseif (k == 'blocks') then want = c.blocks; else want = not v; end
        end
        if (known[k] ~= false and st[k] ~= want) then act[k](want, true); end
    end
    if (was.sampler ~= false and not st.sampler) then act.sampler(true); end
    return 'xiperf on: the fixes back as they were.';
end

local SWITCHES = { encoder = 'The faster texture encoder', compression = 'Texture compression', reuse = 'Texture reuse', blocks = 'The state-block guard', glare = 'Light glare without waiting',
    buffers = 'Model buffers without waiting', net = 'The network table from a copy', sse = 'SSE skinning' };
ashita.events.register('command', 'command_cb', function (e)
    local args = e.command:args();
    if (#args == 0) then return; end
    local cmd = args[1]:lower();
    if (cmd ~= '/xiperf' and cmd ~= '/xp') then return; end
    e.blocked = true;
    local a2 = (args[2] or ''):lower();
    local a3 = (args[3] or ''):lower();
    if (update.command({ a2, args[3] and a3 }, say)) then return; end   -- '/xp update [on|off|now]' (works without the DLL)
    if (lib == nil) then say('xiperf\'s DLL is not loaded.'); return; end
    if (a2 == '') then ui.open[1] = not ui.open[1];
    elseif (a2 == 'status') then status();
    elseif (a2 == 'off' or a2 == 'on') then say(act.all(a2 == 'on'));
    elseif (SWITCHES[a2] ~= nil) then
        -- every switch alike: on or off after it, nothing for what it is now, anything else refused
        if (a3 == 'on' or a3 == 'off') then say(act[a2](a3 == 'on'));
        elseif (a3 == '') then say(('%s is %s (/xp %s on or off).'):fmt(SWITCHES[a2], st[a2] and 'on' or 'off', a2));
        else say(('/xp %s takes on or off, not "%s".'):fmt(a2, args[3])); end
    elseif (a2 == 'profile') then say(act.profile(args[3]));
    elseif (a2 == 'sample') then say(a3 == 'off' and act.sampler(false) or act.sampler(true, args[3]));
    elseif (a2 == 'addons') then
        if (a3 == 'stop') then say(at.stop());
        else
            local secs = tonumber(args[3]);
            local names = nil;
            if (#args > (secs and 3 or 2)) then names = {}; for i = (secs and 4 or 3), #args do names[#names + 1] = args[i]; end end
            say(act.addons(secs, names));
        end
    elseif (a2 == 'report') then say(act.report());
    elseif (a2 == 'bench') then say(a3 == 'stop' and bench.stop() or act.bench(args[3]));
    elseif (a2 == 'mark') then mark(e.command:match('^%S+%s+%S+%s+(.+)$') or 'unnamed');
    else say('/xiperf (or /xp) opens the settings; /xp on, off, status, report, bench, encoder, compression, reuse, blocks, glare, buffers, net, sse, sample, profile, addons, mark, update.'); end
end);
