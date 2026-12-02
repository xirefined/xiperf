--[[
* xiperf - the addon itself, the same on Ashita and Windower: the fixes switched on and off, what is remembered
* (xiperf.cfg), the commands, /xp status and report, the stall log, the profile, the benchmark, the addon test, the
* live readout. It calls the DLL through N (xiperf_native.lua makes it of the ffi exports on Ashita; on Windower the
* DLL is a Lua module with the same functions) and the loader through host. No loader calls here: plain Lua 5.1.
*
* host: name ('ashita' or 'windower'); version; dir (the addon's folder); say(msg); report(lines) (the bug report:
* written and said where, returns what to say); addons_loaded() and script_addons(cfg) (for the addon test: the
* addons loaded now, else those the startup script loads: a list and where from); addon(verb, name) ('load' or
* 'unload' one); old_dlls() (the folder's DLL names, to remove older builds'); unload_hint (how to unload an addon).
--]]

local X = {};

function X.new(host, N)
    local A = {};
    local dir, say = host.dir, host.say;
    local XP = host.cmd or '/xp';   -- (the loader's command, for replies: '/xp' on Ashita, '//xp' on Windower)
    local log = dir .. '\\stalls.log';
    local cfg = dir .. '\\xiperf.cfg';

    -- The remembered choices (xiperf.cfg, one key=value a line): texture compression (off unless turned on; before 2.3
    -- the file said uncompressed=0 for compression on), texture reuse and the state-block guard (on unless turned off),
    -- and the startup script the addon test reads when the loader cannot list the addons loaded (script=<file>;
    -- written by hand).
    local function read_cfg()
        local f = io.open(cfg, 'r');
        local t = '';
        if (f ~= nil) then t = f:read('*a') or ''; f:close(); end
        return {
            compression = t:find('compression=on', 1, true) ~= nil or t:find('uncompressed=0', 1, true) ~= nil,
            reuse = t:find('reuse=off', 1, true) == nil,
            blocks = t:find('blocks=off', 1, true) == nil,
            priority = (function () local p = t:match('priority=(%a+)'); return (p == 'normal' or p == 'high') and p or 'above'; end)(),
            script = t:match('script=([^\r\n]+)'),
        };
    end
    local function save_cfg(c)
        local f = io.open(cfg, 'w');
        if (f ~= nil) then
            f:write(('compression=%s\nreuse=%s\nblocks=%s\npriority=%s\n'):format(c.compression and 'on' or 'off', c.reuse and 'on' or 'off',
                c.blocks and 'on' or 'off', c.priority or 'above'));
            if (c.script ~= nil) then f:write(('script=%s\n'):format(c.script)); end
            f:close();
        end
    end
    A.read_cfg = read_cfg;

    -- What is on now (st), and which fixes did not find their code in this FFXiMain.dll (known[key] == false).
    local st = { sample_ms = 50 };
    local known = {};
    local why = {};   -- (what each fix that did not take said: for the report)
    A.st, A.known = st, known;
    local NOT_KNOWN = 'its code was not found in this FFXiMain.dll (a game update changed it); nothing changed.';
    local function nope(key, msg) known[key] = false; why[key] = msg; if (host.note) then host.note(key .. ': ' .. msg); end return msg; end
    -- A number a command was given, as a whole number within lo..hi: the default when none was given; nil and what to
    -- say when it is not a number; else the value and a note when it was brought within range ('' if not).
    local function number_arg(a, def, lo, hi, unit)
        if (a == nil or a == '') then return def, ''; end
        local v = tonumber(a);
        if (v == nil) then return nil, ('"%s" is not a number.'):format(a); end
        v = math.floor(v);
        if (v < lo) then return lo, (' (%d %s is the least)'):format(lo, unit); end
        if (v > hi) then return hi, (' (%d %s is the most)'):format(hi, unit); end
        return v, '';
    end
    local function plural(n, word) return ('%d %s%s'):format(n, word, n == 1 and '' or 's'); end
    local now = N.now;

    -- The actions, shared by the commands and the window: each turns a fix on or off and returns what it says.
    -- not_ready[key]: its last switch could not be made yet (no Direct3D device, or the game's CPU table not filled),
    -- as against its code not found: loading tries those again at later frames.
    local act = {};
    local not_ready = {};
    local at, bench = { running = false }, { running = false };   -- (the addon test, the benchmark)
    A.act, A.at, A.bench = act, at, bench;
    function act.encoder(on)
        local r = on and N.install() or N.uninstall();
        if (on and r == 0) then return nope('encoder', NOT_KNOWN); end
        if (r ~= 1) then return on and 'could not patch (a thread was inside the encoder); try again.' or 'could not undo; try again.'; end
        st.encoder = on;
        return on and 'Faster texture encoder on.' or 'Faster texture encoder off (the game\'s own).';
    end
    function act.compression(on, nosave)   -- (nosave: /xp off, which does not change what is remembered)
        local r = N.uncompressed(not on);
        if (r == 0) then return nope('compression', NOT_KNOWN); end
        if (r ~= 1) then return 'could not patch right now; try again.'; end
        st.compression = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.compression = on; save_cfg(c);
        return ('Texture compression %s for textures made from now on (remembered).'):format(on and 'on' or 'off');
    end
    function act.reuse(on, nosave)
        not_ready.reuse = N.texpool(on) ~= 1 or nil;
        if (not_ready.reuse) then return 'no Direct3D device yet; nothing changed.'; end
        st.reuse = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.reuse = on; save_cfg(c);
        return on and 'Textures reused instead of made anew (remembered).' or 'Textures made anew each time, as the game does (remembered).';
    end
    function act.blocks(on, nosave)
        not_ready.blocks = N.sbguard(on) ~= 1 or nil;
        if (not_ready.blocks) then return 'no Direct3D device yet; nothing changed.'; end
        st.blocks = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.blocks = on; save_cfg(c);
        return on and 'State blocks hold what they saved (remembered).' or 'State blocks made from now on keep only what the graphics driver keeps, as without xiperf; what blocks hold now is let go of as each is deleted (remembered).';
    end
    -- The game's CPU priority (2.38): 'normal', 'above' (the default) or 'high', remembered; nosave: for /xp off and on.
    local PRIORITY = { normal = 1, above = 2, high = 3 };
    local PRIORITY_SAID = { normal = 'normal, as other programs', above = 'above normal: before other programs',
        high = 'high: before other programs and much of Windows (for playing)' };
    -- (2.49) when the last change was taken but the class stayed (bit 4; a hook in front of SetPriorityClass alone is
    -- gone past, below it): what holds it, as far as xiperf can tell. Bits by arithmetic: Windower's Lua has no bit library.
    local function held_by()
        local w = N.priority_held();
        if (math.floor(w / 4) % 2 ~= 1) then return nil; end
        local at = ({ [0] = 'another level', 'normal', 'above normal', 'high' })[N.priority_now()] or '?';
        local by = (w % 2 == 1) and 'the Windows job the game was started in fixes it' or 'something outside xiperf holds it';
        return ('Windows keeps the game\'s CPU priority at %s: %s'):format(at, by);
    end
    function act.priority(level, nosave)
        if (level == nil or level == '') then
            local h = held_by();
            if (h ~= nil) then return h .. '.'; end
            return ('The game\'s CPU priority is %s (%s priority normal, above or high).'):format(PRIORITY_SAID[st.priority or 'normal'], XP);
        end
        if (PRIORITY[level] == nil) then return ('%s priority takes normal, above or high, not "%s".'):format(XP, level); end
        local r = N.priority(PRIORITY[level]);
        if (r == -1) then return (held_by() or 'Windows did not change the game\'s CPU priority') .. '; nothing changed.'; end
        if (r ~= 1 and r ~= 2) then   -- (2: set past a hook in front of SetPriorityClass, 2.49)
            return 'Windows did not let the game\'s priority be changed; nothing changed.';
        end
        st.priority = level;
        if (nosave) then return ''; end
        local c = read_cfg(); c.priority = level; save_cfg(c);
        return ('The game\'s CPU priority is %s (remembered).'):format(PRIORITY_SAID[level]);
    end
    function act.glare(on)
        if (N.glare(on) ~= 1) then return nope('glare', NOT_KNOWN); end
        st.glare = on;
        return on and 'Light glare read without waiting for the GPU.' or 'Light glare read the game\'s way (waiting for the GPU).';
    end
    function act.buffers(on)
        if (N.vb(on) ~= 1) then return nope('buffers', NOT_KNOWN); end
        st.buffers = on;
        return on and 'Model buffers locked without waiting for the GPU.' or 'Model buffers locked the game\'s way (waiting for the GPU).';
    end
    function act.sse(on)
        local r = N.sse(on);
        not_ready.sse = r == -2 or nil;
        if (r == -2) then return 'the game has not filled its CPU table yet; nothing changed.'; end
        if (r == 0) then return nope('sse', NOT_KNOWN); end
        if (r == -1) then return nope('sse', 'This CPU has no SSE; nothing changed.'); end
        st.sse = on;
        return on and 'Characters skinned with the game\'s own SSE code.' or 'Characters skinned with the game\'s x87 code (as on AMD CPUs).';
    end
    function act.pads(on)
        local r = N.pads(on);
        if (r == 0) then return nope('pads', NOT_KNOWN); end
        if (r == -1) then return nope('pads', 'this Windows has no device notifications (Windows 8 and later have them); nothing changed.'); end
        st.pads = on;
        return on and 'The gamepad looked for only when a device comes or goes.' or 'The gamepad looked for again every 1.5 s while missing, as the game does.';
    end
    function act.net(on)
        if (N.net(on) ~= 1) then return nope('net', 'Windows\' GetIfTable cannot be hooked here; nothing changed.'); end
        st.net = on;
        return on and 'Network numbers from a copy refreshed twice a second.' or 'Network numbers asked of Windows each time, as the game does.';
    end
    -- `/xiperf report`: each fix's state and what each has done, with the loader's part (on Ashita the suite's
    -- xireport.lua: the versions, the game's build, Windows or Wine, the CPU, which Direct3D 8; no paths or names).
    local FIXES = { 'encoder', 'compression', 'reuse', 'blocks', 'glare', 'buffers', 'sse', 'net', 'pads' };
    function A.report_lines()
        local s = N.stats(10);
        local lines = {};
        for _, k in ipairs(FIXES) do
            local state = known[k] == false and ('did not take: ' .. (why[k] or '?')) or (st[k] and 'on' or 'off');
            lines[#lines + 1] = ('%s: %s'):format(k, state);
        end
        lines[#lines + 1] = ('priority: %s (Windows says %s%s)'):format(st.priority or 'not set', ({ [0] = 'another', 'normal', 'above normal', 'high' })[N.priority_now()] or '?',
            (N.priority_hook() ~= '' and ('; SetPriorityClass hooked in ' .. N.priority_hook()) or '')
            .. (N.priority_held() % 2 == 1 and '; a job fixes it' or '')
            .. (math.floor(N.priority_held() / 4) % 2 == 1 and '; the last change did not take' or ''));
        lines[#lines + 1] = ('address space: %.0f of %.0f MB; long frames: %d'):format(s[5], s[6], N.long_frames());
        lines[#lines + 1] = ('threads: %s'):format(A.watch_line() or 'the stall log is off');
        -- what each fix has done so far (a test can see it worked: texture reuse kept and handed some back)
        local t = N.texpool_stats(10);
        lines[#lines + 1] = ('reuse counts: %d made, %d handed back, %d kept, %d let go of, %d kept now (%.1f of %.0f MB%s), %d not the game\'s')
            :format(t[1], t[2], t[3], t[4], t[5], t[6], t[8], t[9] == 1 and ', none while the address space is low' or '', t[7]);
        local b = N.sbguard_stats(12);
        lines[#lines + 1] = ('blocks counts: %d blocks, %d objects held now, %d references taken, %d slots read back from the device, %d slots not known')
            :format(b[1], b[2], b[3], b[4], b[5]);
        local ub = N.sbguard_unseen();
        lines[#lines + 1] = ('blocks made: %d with all state, %d other kinds, %d recorded, %d deleted; applied: %d never seen made (tokens %s), %d seen but not known')
            :format(b[6], b[7], b[8], b[9], b[10], ub ~= '' and ub or 'none', b[11]);
        local g = N.glare_stats(6);
        lines[#lines + 1] = ('glare counts: %d lights read in all, %d new lights'):format(g[2], g[5]);
        local v = N.vb_stats(5);
        lines[#lines + 1] = ('buffers counts: %d locks, %d without waiting'):format(v[1], v[2]);
        lines[#lines + 1] = ('encoder counts: blocks DXT1 %d, DXT3 %d, DXT5 %d; bump maps %d texels'):format(s[0], s[1], s[2], s[8]);
        if (N.device_note) then lines[#lines + 1] = N.device_note(); end
        return lines;
    end
    -- which threads the stall log and a profile running sample, against the one seen drawing (the thread that sets
    -- textures, as the state-block guard's hook sees it): the line /xp status and the report show; nil when neither runs
    function A.watch_line()
        local s = N.stats(13);
        local draw = s[12] or 0;
        local parts = {};
        for _, w in ipairs({ { 'stall log', s[10] or 0 }, { 'profile', s[11] or 0 } }) do
            if (w[2] ~= 0) then
                parts[#parts + 1] = ('%s samples thread %d%s'):format(w[1], w[2], draw == 0 and '' or
                    (w[2] == draw and ', the one that draws' or (', NOT the one that draws (%d)'):format(draw)));
            end
        end
        if (#parts == 0) then return nil; end
        return table.concat(parts, '; ') .. (draw == 0 and ' (which thread draws is seen only while the state-block guard is on)' or '');
    end
    function act.report() return host.report(A.report_lines()); end
    function act.sampler(on, ms)
        N.sampler_stop();
        st.sampler = false;
        if (not on) then return 'Stall log off.'; end
        local note;
        ms, note = number_arg(ms ~= nil and tostring(ms) or nil, st.sample_ms or 50, 5, 10000, 'ms');
        if (ms == nil) then return note; end
        if (N.sampler_start(log, ms) ~= 1) then return 'could not start the stall log.'; end
        st.sampler = true; st.sample_ms = ms;
        return ('Logging frames over %d ms to stalls.log%s.'):format(ms, note);
    end

    -- The profile: started here, its summary read from its file once the DLL says it is done.
    local prof = { running = false };
    A.prof = prof;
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
        if (secs == nil) then return note .. ' (' .. XP .. ' profile [seconds])'; end
        if (prof.running) then return 'A profile is already running.'; end
        if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
        local p = ('%s\\profile_%s.txt'):format(dir, os.date('%Y%m%d_%H%M%S'));
        if (N.profile(p, secs * 1000) ~= 0) then return 'A profile is already running.'; end
        prof.running = true; prof.path = p; prof.ends = now() + secs;
        return ('Profiling the game for %d s%s, to %s.'):format(secs, note, p);
    end

    -- The addon test: what each addon costs the game's thread. For each addon, AT_PAIRS pairs of a short measure with
    -- it and one right after without it, and the median of the pairs' differences (2.17 had a baseline at each end,
    -- 2.18 one long pair an addon: in a busy spot the scene moved by more than most addons cost, from one 15 s to the
    -- next); in each, the game thread's CPU time per frame (what the frame rate cap hides: with headroom the frame
    -- time stays at the cap's), and the frame time. Driven from each frame, a phase at a time.
    local AT_PAIRS = 3;
    at.list = nil;
    function at.names()
        if (at.list == nil) then
            at.list = host.addons_loaded(); at.source = 'loaded now';
            if (#at.list == 0) then at.list, at.source = host.script_addons(read_cfg()); end
        end
        return at.list;
    end
    function at.estimate(secs, n) return (n or #at.names()) * AT_PAIRS * (2 * secs + 6); end
    function act.addons(secs, names)
        if (at.running) then return 'The addon test is already running (' .. XP .. ' addons stop).'; end
        if (bench.running or prof.running) then return 'Wait for the profile or the benchmark to finish first.'; end
        local note;
        secs, note = number_arg(secs, 5, 3, 60, 's');
        if (secs == nil) then return note; end
        local list = names or at.names();
        if (names ~= nil) then   -- (named: each must be one loaded, or in the startup script when the loader cannot list them)
            local have, missing = {}, {};
            for _, n in ipairs(at.names()) do have[n:lower()] = true; end
            if (next(have) ~= nil) then
                for _, n in ipairs(names) do if (not have[n:lower()]) then missing[#missing + 1] = n; end end
            end
            if (#missing > 0) then
                return ('No loaded addon called %s (%s shows them).'):format(table.concat(missing, ', '), host.list_hint or 'the loader');
            end
        end
        if (#list == 0) then return ('No addons to test: none in %s, and none named.'):format(at.source or 'the startup script'); end
        at.phases = {};
        for _, n in ipairs(list) do
            for c = 1, AT_PAIRS do
                at.phases[#at.phases + 1] = { kind = 'with', name = n, label = ('with %s (%d of %d)'):format(n, c, AT_PAIRS) };
                at.phases[#at.phases + 1] = { kind = 'without', name = n, label = ('without %s (%d of %d)'):format(n, c, AT_PAIRS) };
            end
        end
        at.secs = secs; at.idx = 0; at.running = true; at.results = nil; at.out = nil;
        at.ends_all = now() + at.estimate(secs, #list);
        at.next_phase();
        return ('Testing %s, %d s each%s: about %d s. Stand still somewhere busy.'):format(plural(#list, 'addon'), secs, note, at.estimate(secs, #list));
    end
    function at.next_phase()
        at.idx = at.idx + 1;
        local ph = at.phases[at.idx];
        if (ph == nil) then at.finish(); return; end
        if (ph.kind == 'without') then host.addon('unload', ph.name); end
        at.step = 'settle'; at.t_end = now() + (ph.kind == 'without' and 2 or 1);
    end
    function at.tick(t, dt)
        local ph = at.phases[at.idx];
        if (ph == nil) then return; end
        if (at.step == 'settle') then
            if (t >= at.t_end) then at.step = 'measure'; at.t_end = t + at.secs; at.n = 0; at.sum = 0; at.c0 = N.thread_ms(); end
        elseif (at.step == 'measure') then
            at.n = at.n + 1; at.sum = at.sum + dt;
            if (t >= at.t_end) then
                ph.cpu = (N.thread_ms() - at.c0) / math.max(1, at.n);
                ph.frame = at.sum / math.max(1, at.n);
                if (ph.kind == 'without') then host.addon('load', ph.name); at.step = 'back'; at.t_end = t + 3;
                else at.next_phase(); end
            end
        elseif (at.step == 'back') then
            if (t >= at.t_end) then at.next_phase(); end
        end
    end
    function at.stop()
        if (not at.running) then return 'The addon test is not running.'; end
        local ph = at.phases[at.idx];
        if (ph ~= nil and ph.kind == 'without' and at.step ~= 'back') then host.addon('load', ph.name); end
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
                :format(base, AT_PAIRS),
        };
        for _, r in ipairs(rows) do
            out[#out + 1] = ('%-14s %+.2f ms a frame +/- %.2f (%+.1f%%)  with it %.2f ms, frame without %.2f ms%s'):format(r.name, -r.save, r.spread,
                r.with > 0 and -100 * r.save / r.with or 0, r.with, r.frame, math.abs(r.save) > r.spread and '' or '  (noise)');
        end
        at.results = rows; at.out = out; at.base = base;
        local p = ('%s\\addons_%s.txt'):format(dir, os.date('%Y%m%d_%H%M%S'));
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
        return ('%s (%d of %d), about %d s left'):format(ph and ph.label or '', at.idx, #at.phases, math.max(0, math.ceil(at.ends_all - now())));
    end

    -- `/xiperf bench [s]`: xiperf's fixes against the game's own way, in the same scene. Every BENCH_PHASE seconds all
    -- the fixes that are on go off, or back on, in turn (the first second after each switch not counted), for s
    -- seconds (60 by default, a whole number of on-off pairs). Each half: its frames' average rate, median, 1% low (the
    -- 99th percentile frame), worst, frames over 50 ms, and the game thread's CPU time per frame (what a frame-rate cap
    -- hides). Compression is left as it is (it changes only textures made from then on). To bench_<time>.txt.
    local BENCH_PHASE, BENCH_SETTLE = 5, 1;
    local BENCH_FIXES = { 'encoder', 'reuse', 'glare', 'buffers', 'sse', 'net', 'pads' };
    function bench.set(on)
        for _, k in ipairs(bench.keep) do act[k](on, true); end   -- (not remembered: only for the benchmark)
        bench.on = on; bench.t0 = now(); bench.c0 = nil;
    end
    function act.bench(secs)
        if (bench.running) then return 'The benchmark is already running (' .. XP .. ' bench stop).'; end
        if (at.running or prof.running) then return 'Wait for the profile or the addon test to finish first.'; end
        local note;
        secs, note = number_arg(secs, 60, 20, 600, 's');
        if (secs == nil) then return note .. (' (%s bench [seconds] or %s bench stop)'):format(XP, XP); end
        secs = math.floor(secs / (2 * BENCH_PHASE) + 0.5) * 2 * BENCH_PHASE;
        local keep = {};
        for _, k in ipairs(BENCH_FIXES) do if (st[k] and known[k] ~= false) then keep[#keep + 1] = k; end end
        if (#keep == 0) then return 'No fixes are on to compare.'; end
        bench.keep = keep; bench.secs = secs; bench.ends = now() + secs; bench.out = nil;
        bench.half = { [true] = { ms = {}, cpu = 0, n = 0 }, [false] = { ms = {}, cpu = 0, n = 0 } };
        bench.running = true;
        bench.set(true);
        return ('Benchmark for %d s%s: %s on and off every %d s. Keep doing the same thing (standing in a busy town is best).')
            :format(secs, note, table.concat(keep, ', '), BENCH_PHASE);
    end
    function bench.left() return math.max(0, (bench.ends or 0) - now()); end
    function bench.tick(t, dt)
        local h = bench.half[bench.on];
        if (t - bench.t0 >= BENCH_SETTLE) then
            if (bench.c0 == nil) then bench.c0 = N.thread_ms();
            else h.ms[#h.ms + 1] = dt; h.n = h.n + 1; end
        end
        if (t >= bench.ends or t - bench.t0 >= BENCH_PHASE) then
            if (bench.c0 ~= nil) then h.cpu = h.cpu + (N.thread_ms() - bench.c0); end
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
                    :format(name, s.fps, s.median, s.low, s.worst, s.over, s.cpu);
            end
            out[#out + 1] = ('%d s, %d frames with xiperf\'s fixes on and %d with them off (%s).'):format(bench.secs, on.n, off.n, table.concat(bench.keep, ', '));
            out[#out + 1] = row('fixes on', on);
            out[#out + 1] = row('off', off);
            out[#out + 1] = ('With them on: %+.1f%% frame rate, %+.1f%% 1%% low, %+.2f ms game thread a frame.')
                :format(100 * (on.fps / off.fps - 1), 100 * (on.low / off.low - 1), on.cpu - off.cpu);
            if (on.fps > 0 and math.abs(on.fps - off.fps) / on.fps < 0.01) then
                out[#out + 1] = 'The frame rates are within 1%: the game is probably at a frame-rate cap. The game thread\'s time shows what is saved.';
            end
        end
        bench.out = out;
        local p = ('%s\\bench_%s.txt'):format(dir, os.date('%Y%m%d_%H%M%S'));
        local f = io.open(p, 'w');
        if (f ~= nil) then
            f:write(('xiperf %s benchmark (%s), %s\n%s\n'):format(host.version, host.name, os.date('%Y-%m-%d %H:%M'), N.env()));
            for _, l in ipairs(out) do f:write(l .. '\n'); end
            f:close();
        end
        bench.path = p;
        say('benchmark done (' .. p .. '):');
        for _, l in ipairs(out) do say(l); end
    end

    -- The live readout: frame times measured each frame (a ring of the last FT_N: 5 s at up to 240 fps), and the
    -- fixes' counts.
    local FT_N = 1200;
    local ft_t, ft_ms, ft_i, ft_n = {}, {}, 0, 0;
    local last_t = nil;
    local function frames()
        local t = now();
        local n, worst = 0, 0;
        for k = 0, ft_n - 1 do
            local i = (ft_i - k - 1) % FT_N + 1;
            if (t - ft_t[i] > 5) then break; end
            if (ft_ms[i] > worst) then worst = ft_ms[i]; end
            if (t - ft_t[i] <= 1) then n = n + 1; end
        end
        return n, worst;
    end
    function A.live()
        local n, worst = frames();
        local s, g, tp, v = N.stats(10), N.glare_stats(6), N.texpool_stats(10), N.vb_stats(5);
        return { fps = n, worst = worst, lights = g[1], reused = tp[2], made = tp[1], vb_fast = v[2], vb_asked = v[1],
                 as_used = s[5], as_total = s[6] };
    end

    function A.status()
        -- (first, the build running and since when: install.ps1 stamps the entry with this checkout's build, so a picture
        -- or measurement of a fix can be checked against the build that has it)
        say(('xiperf %s running, loaded at %s.'):format(host.version, st.loaded_at or '?'));
        local s = N.stats(10);
        local fps, worst = frames();
        say(('%d fps; the worst frame in the last 5 s %.0f ms.'):format(fps, worst));
        say(('encoder %s, compression %s; blocks DXT1 %d, DXT3 %d, DXT5 %d in %.1f ms; bump maps %d texels in %.1f ms; address space %.0f of %.0f MB; long frames %d')
            :format(s[4] == 1 and 'ON' or 'off', s[7] == 1 and 'off' or 'ON', s[0], s[1], s[2], s[3], s[8], s[9], s[5], s[6], N.long_frames()));
        local wl = A.watch_line();
        if (wl ~= nil) then say(wl:sub(1, 1):upper() .. wl:sub(2) .. '.'); end
        local g = N.glare_stats(6);
        say(('light glare without waiting %s: %d read last frame, %d in all, %d new lights%s'):format(g[0] == 1 and 'ON' or 'off', g[1], g[2], g[5],
            g[3] ~= 0 and (' (last passed on: reason %d, formats %d)'):format(g[3], g[4]) or ''));
        local t = N.texpool_stats(10);
        say(('texture reuse %s: %d made, %d handed back, %d kept, %d let go of; %d kept now (%.1f of %.0f MB%s); %d not the game\'s (passed through)')
            :format(t[0] == 1 and 'ON' or 'off', t[1], t[2], t[3], t[4], t[5], t[6], t[8], t[9] == 1 and ', none while the address space is low' or '', t[7]));
        local b = N.sbguard_stats(12);
        say(('state-block guard %s: %d blocks, %d objects held now, %d references taken in all'):format(b[0] == 1 and 'ON' or 'off', b[1], b[2], b[3]));
        say(act.priority());
        local v = N.vb_stats(5);
        say(('model buffers without waiting %s: %d locks, %d without waiting'):format(v[0] == 1 and 'ON' or 'off', v[1], v[2]));
        local n = N.net_stats(4);
        local x = N.sse_stats(2);
        say(('SSE skinning %s%s'):format(x[0] == 1 and 'ON' or 'off', x[0] == 1 and (x[1] == 0 and ' (the game had not found SSE: an AMD CPU)' or ' (the game had found it too)') or ''));
        local p = N.pads_stats(4);
        say(('gamepad search %s: %d searches made, %d passed (nothing came or went), %d device changes'):format(p[0] == 1 and 'ON' or 'off', p[1], p[2], p[3]));
        say(('network table from a copy %s: %d calls answered from it, %d asked of Windows, %d refreshes'):format(n[0] == 1 and 'ON' or 'off', n[1], n[2], n[3]));
        if (prof.running) then say(('profile running, %d s left.'):format(math.max(0, math.ceil(prof.left())))); end
        if (bench.running) then say(('benchmark running, %d s left.'):format(math.ceil(bench.left()))); end
        if (at.running) then say('addon test: ' .. at.status()); end
    end

    -- `/xiperf mark <label>`: a timestamped label in marks.log, so frame captures can be matched to settings.
    local function mark(label)
        local w, e = N.draw_distance();
        local line = ('%s\t%s\tworld=%s\tentity=%s\n'):format(os.date('%Y-%m-%d %H:%M:%S'), label, tostring(w), tostring(e));
        local f = io.open(dir .. '\\marks.log', 'a');
        if (f ~= nil) then f:write(line); f:close(); end
        say(('marked "%s" (world draw distance %s, entity %s)'):format(label, tostring(w), tostring(e)));
    end

    -- Older builds' DLLs (xiperf.dll, xiperf-<x.y>.dll, xiperf-<x.y>-windower.dll): one the game still has loaded
    -- fails to delete, harmlessly.
    local function remove_old_dlls()
        local mine = host.dll_name:lower();
        for _, f in ipairs(host.old_dlls()) do
            local name = (tostring(f):match('[^\\/]+$') or ''):lower();
            if (name ~= mine and (name == 'xiperf.dll' or name:match('^xiperf%-[%d%.]+%.dll$') or name:match('^xiperf%-[%d%.]+%-windower%.dll$'))) then
                os.remove(dir .. '\\' .. name);
            end
        end
    end

    -- What loading could not switch yet (not_ready), tried again 1 s on, then 2, 4 ... 64 s after each try; what is
    -- still not ready then is said. Dropped when that switch is used meanwhile (its command, /xp off or on).
    local retry = nil;   -- { list = { { key, on, short } }, at = when, gap = s }
    local function retry_later(key, on, short)
        retry = retry or { list = {}, gap = 1, at = now() + 1 };
        retry.list[#retry.list + 1] = { key = key, on = on, short = short };
    end
    local function cancel_retry(key)   -- (nil: all)
        if (retry == nil) then return; end
        for i = #retry.list, 1, -1 do if (key == nil or retry.list[i].key == key) then table.remove(retry.list, i); end end
        if (#retry.list == 0) then retry = nil; end
    end
    local function retry_now()
        local left, gap = {}, retry.gap * 2;
        for _, r in ipairs(retry.list) do
            local msg = act[r.key](r.on, true);
            if (st[r.key] == r.on) then say(r.short .. ' on now (the game was not ready for it at load).');
            elseif (not_ready[r.key] and gap <= 64) then left[#left + 1] = r;
            else say(r.short .. ': ' .. msg); end
        end
        retry = #left > 0 and { list = left, gap = gap, at = now() + gap } or nil;
    end

    -- the DLL loaded: what is remembered switched on, and what did not take said. at_first_frame: made at the first
    -- frame instead (Windower holds the game while its load event runs, and each switch waits for a frame on the
    -- thread that draws; from its startup script the game may not have its device yet either)
    local load_pending = false;
    function A.load(at_first_frame)
        if (at_first_frame) then load_pending = true; return; end
        load_pending = false;
        st.loaded_at = os.date('%H:%M:%S');   -- (for /xp status)
        remove_old_dlls();
        local c = read_cfg();
        local said, waiting = {}, {};
        local function try(key, on, short)   -- (what did not take is said, on or off; what was not ready, tried later)
            local msg = act[key](on);
            if (st[key] == on) then said[#said + 1] = short;
            elseif (not_ready[key]) then waiting[#waiting + 1] = short; retry_later(key, on, short);
            else say(short .. ': ' .. msg); end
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
        try('pads', true, 'gamepad search');
        if (c.reuse) then try('reuse', true, 'texture reuse'); else st.reuse = false; end
        do   -- (the remembered priority: said only when it is not the default, or did not take)
            local msg = act.priority(c.priority, true);
            if (st.priority ~= c.priority) then say('priority: ' .. msg); elseif (c.priority ~= 'normal') then said[#said + 1] = c.priority .. ' priority'; end
        end
        act.sampler(true, 50);
        say(('on: %s; stall log over 50 ms.%s %s'):format(table.concat(said, ', '),
            #waiting > 0 and (' Once the game is ready: %s.'):format(table.concat(waiting, ', ')) or '', host.settings_hint or ''));
    end

    -- later: the DLL's switches handed to the next frame (Ashita: an unload comes on the command's thread, not the
    -- one drawing; the DLL stays loaded and does them at its next Present)
    function A.unload(later)
        if (load_pending) then load_pending = false; return; end   -- (unloaded before its first frame: nothing on)
        if (at.running) then at.stop(); end   -- (the addon out is loaded back)
        -- (a benchmark under way just stops: not bench.stop(), which turns the fixes back on, here on Ashita from the
        -- thread the unload came on while the game draws, and on Windower a wait each; every fix goes off below anyway)
        bench.running = false;
        if (later and N.unload_later ~= nil) then N.unload_later(); return; end
        if (N.unload_now ~= nil) then N.unload_now(); return; end   -- (every switch below in one call, where the DLL has it)
        N.sampler_stop();
        N.profile_unhook();  -- (a profile under way: its hooks out; its thread ends by itself)
        N.uncompressed(false);
        N.glare(false);
        N.texpool(false);
        N.sbguard(false);   -- (every reference held let go of)
        N.priority(0);      -- (the game's priority as it was before xiperf)
        N.vb(false);
        N.net(false);
        N.sse(false);
        N.pads(false);
        N.uninstall();   -- the DLL stays loaded (pinned), so this is safe even if it fails
    end

    -- each frame: the frame boundary for the stall log and the profile, the frame time, the tests' steps, the
    -- profile's end (its summary; said unless the loader shows it: ui_open)
    function A.frame(ui_open)
        if (load_pending) then A.load(); end
        N.frame();
        local t = now();
        if (retry ~= nil and t >= retry.at and not bench.running and not at.running) then retry_now(); end
        if (last_t ~= nil) then
            ft_i = ft_i % FT_N + 1; ft_t[ft_i] = t; ft_ms[ft_i] = (t - last_t) * 1000;
            if (ft_n < FT_N) then ft_n = ft_n + 1; end
            if (at.running) then at.tick(t, (t - last_t) * 1000); end
            if (bench.running) then bench.tick(t, (t - last_t) * 1000); end
        end
        last_t = t;
        if (prof.running and prof.left() <= 0 and N.profile_busy() == 0) then
            prof.running = false;
            prof.summary = summarize(prof.path);
            if (not ui_open) then
                say('profile done: ' .. prof.path);
                for _, l in ipairs(prof.summary) do say(l); end
            end
        end
    end

    -- `/xp off`: every fix off (the game as without xiperf: its own encoder, compression, its waits), the stall log
    -- too; what is remembered is not changed. `/xp on` puts back what was on before (or every fix, after a reload).
    local all_was = nil;
    local ALL_GAME_WAY = { encoder = false, compression = true, reuse = false, blocks = false, glare = false, buffers = false, sse = false, net = false, pads = false };
    function act.all(on)
        if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
        cancel_retry();
        if (not on) then
            if (all_was ~= nil) then return 'xiperf is off already (' .. XP .. ' on).'; end
            all_was = { sampler = st.sampler };
            for k, v in pairs(ALL_GAME_WAY) do
                all_was[k] = st[k];
                if (known[k] ~= false and st[k] ~= v) then act[k](v, true); end
            end
            if (st.sampler) then act.sampler(false); end
            all_was.priority = st.priority;
            if (st.priority and st.priority ~= 'normal') then N.priority(0); st.priority = nil; end   -- (as it was before xiperf)
            return 'xiperf off: every fix off, the stall log stopped and the priority as it was, the game as without it (' .. XP .. ' on puts them back).';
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
        act.priority(was.priority or c.priority, true);
        return 'xiperf on: the fixes back as they were.';
    end

    local SWITCHES = { encoder = 'The faster texture encoder', compression = 'Texture compression', reuse = 'Texture reuse', blocks = 'The state-block guard', glare = 'Light glare without waiting',
        buffers = 'Model buffers without waiting', net = 'The network table from a copy', sse = 'SSE skinning', pads = 'The gamepad search when a device comes or goes' };
    --[[ A command after /xiperf or /xp: args (the words, as typed: args[1] the command's own word), line (the whole
    * line, for a mark's label). Returns false for none given (the loader then opens its window, or says the list). --]]
    function A.command(args, line)
        local a2 = (args[2] or ''):lower();
        local a3 = (args[3] or ''):lower();
        if (a2 == '') then return false; end
        if (a2 == 'status') then A.status();
        elseif (a2 == 'off' or a2 == 'on') then say(act.all(a2 == 'on'));
        elseif (SWITCHES[a2] ~= nil) then
            -- every switch alike: on or off after it, nothing for what it is now, anything else refused
            if (a3 == 'on' or a3 == 'off') then cancel_retry(a2); say(act[a2](a3 == 'on'));
            elseif (a3 == '') then say(('%s is %s (%s %s on or off).'):format(SWITCHES[a2], st[a2] and 'on' or 'off', XP, a2));
            else say(('%s %s takes on or off, not "%s".'):format(XP, a2, args[3])); end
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
        elseif (a2 == 'priority') then say(act.priority(a3));
        elseif (a2 == 'report') then say(act.report());
        elseif (a2 == 'bench') then say(a3 == 'stop' and bench.stop() or act.bench(args[3]));
        elseif (a2 == 'mark') then mark((line or ''):match('^%S+%s+%S+%s+(.+)$') or 'unnamed');
        else say(('%s (or %s)%s; %s on, off, status, report, bench, priority, encoder, compression, reuse, blocks, glare, buffers, net, sse, pads, sample, profile, addons, mark%s.')
            :format((XP:gsub('xp$', 'xiperf')), XP, host.name == 'ashita' and ' opens the settings' or '', XP, host.name == 'ashita' and ', update' or '')); end
        return true;
    end

    return A;
end

return X;
