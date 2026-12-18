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
    -- the CPU priority, how the game's x87 code is run (auto: exact on a Mac, off elsewhere),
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
            x87 = (function () local v = t:match('x87=(%a+)'); return (v == 'off' or v == 'exact' or v == 'fast') and v or 'auto'; end)(),
            script = t:match('script=([^\r\n]+)'),
        };
    end
    local function save_cfg(c)
        local f = io.open(cfg, 'w');
        if (f ~= nil) then
            f:write(('compression=%s\nreuse=%s\nblocks=%s\npriority=%s\nx87=%s\n'):format(c.compression and 'on' or 'off', c.reuse and 'on' or 'off',
                c.blocks and 'on' or 'off', c.priority or 'above', c.x87 or 'auto'));
            if (c.script ~= nil) then f:write(('script=%s\n'):format(c.script)); end
            f:close();
        end
    end
    A.read_cfg = read_cfg;

    -- What is on now (st), and which fixes did not find their code in this FFXiMain.dll (known[key] == false).
    local st = { sample_ms = 50 };
    local known = {};
    local why = {};   -- (what each fix that did not take said: for the report)
    local why_short = {};   -- (the same in a few words: for /xp status's Not working lines)
    local aside = {};   -- (a fix that stays out on purpose where it would only cost: said as such, not as a fault)
    A.st, A.known, A.aside = st, known, aside;
    -- Each fix's name in what a player reads (the replies, /xp status, the load's problem line): the settings window's
    -- labels, kept the same as xiperf_ui.lua's.
    local NAME = { encoder = 'Faster texture encoder', compression = 'Texture compression', reuse = 'Reuse textures', blocks = 'State-block guard',
        glare = 'Light glare', buffers = 'Model buffers', sse = 'SSE skinning', net = 'Network numbers', pads = 'Gamepad search', events = 'Addon draw events', skin = 'Skinned vertices', shadows = 'Character shadows', login = 'Login wait' };
    local function lc(s) return s:sub(2, 2):match('%l') and (s:sub(1, 1):lower() .. s:sub(2)) or s; end   -- (mid-sentence; 'SSE' stays)
    local NOT_KNOWN = 'its code was not found in this FFXiMain.dll (a game update changed it); nothing changed.';
    local NOT_KNOWN_SHORT = 'its code isn\'t in this game version';
    -- (VanaCore loaded in the game: it changes the game's code in some of the places xiperf looks, for fixes of its own
    -- (its dxvk.fixes on renderer=d3d8, its texture path), so a fix's code not found there is VanaCore's doing, not a
    -- game update's: said so, and the fix counted as off on purpose, not as a fault)
    local VANACORE = 'its code isn\'t as this game version has it, and VanaCore, loaded in this game, changes the game\'s code there (perhaps doing the same itself); nothing changed.';
    local VANACORE_SHORT = 'VanaCore changes this code here';
    -- a fix that did not take: the reason kept for the report and status, and the reply: one line, what and why
    local function nope(key, msg, short)
        known[key] = false; why[key] = msg; why_short[key] = short or NOT_KNOWN_SHORT;
        if (host.note) then host.note(key .. ': ' .. msg); end
        return ('Couldn\'t switch %s: %s.'):format(lc(NAME[key]), why_short[key]);
    end
    -- a fix whose code was not found: under VanaCore, VanaCore's doing; else a game update's
    local function not_found(key)
        if (N.vanacore ~= nil and N.vanacore() == 1) then aside[key] = true; return nope(key, VANACORE, VANACORE_SHORT); end
        return nope(key, NOT_KNOWN);
    end
    -- A number a command was given, as a whole number within lo..hi: the default when none was given; nil and what to
    -- say when it is not a number (what the command takes: what, e.g. '/xp sample', and or_word, the word it takes
    -- instead); else the value and a note when it was brought within range ('' if not).
    local function number_arg(a, def, lo, hi, unit, what, or_word)
        if (a == nil or a == '') then return def, ''; end
        local v = tonumber(a);
        if (v == nil) then return nil, ('%s takes %d to %d %s%s.'):format(what, lo, hi, unit, or_word and (', or ' .. or_word) or ''); end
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
        if (on and r == 0) then return not_found('encoder'); end
        if (r ~= 1) then return on and 'Couldn\'t switch the faster texture encoder on: the game was using it. Try again.' or 'Couldn\'t switch the faster texture encoder off. Try again.'; end
        st.encoder = on;
        return on and 'Faster texture encoder: on.' or 'Faster texture encoder: off, the game\'s own.';
    end
    -- a switch that could not be made yet (no Direct3D device, or the game's CPU table not filled): the reply
    local function not_yet(key) return ('Couldn\'t switch %s yet: the game isn\'t ready. Try again in a moment.'):format(lc(NAME[key])); end
    function act.compression(on, nosave)   -- (nosave: /xp off, which does not change what is remembered)
        local r = N.uncompressed(not on);
        if (r == 0) then return not_found('compression'); end
        if (r ~= 1) then return 'Couldn\'t switch texture compression. Try again.'; end
        st.compression = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.compression = on; save_cfg(c);
        return ('Texture compression: %s, for textures made from now on (remembered).'):format(on and 'on' or 'off');
    end
    function act.reuse(on, nosave)
        not_ready.reuse = N.texpool(on) ~= 1 or nil;
        if (not_ready.reuse) then return not_yet('reuse'); end
        st.reuse = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.reuse = on; save_cfg(c);
        return ('Reuse textures: %s (remembered).'):format(on and 'on' or 'off');
    end
    function act.blocks(on, nosave)
        not_ready.blocks = N.sbguard(on) ~= 1 or nil;
        if (not_ready.blocks) then return not_yet('blocks'); end
        st.blocks = on;
        if (nosave) then return ''; end
        local c = read_cfg(); c.blocks = on; save_cfg(c);
        return ('State-block guard: %s (remembered).'):format(on and 'on' or 'off');
    end
    -- The game's CPU priority (2.38): 'normal', 'above' (the default) or 'high', remembered; nosave: for /xp off and on.
    local PRIORITY = { normal = 1, above = 2, high = 3 };
    local PRIORITY_SAID = { normal = 'normal', above = 'above normal', high = 'high' };
    local PRIORITY_NOW = { [0] = 'another level', 'normal', 'above normal', 'high' };   -- (what Windows says it is)
    -- (2.49) when the last change was taken but the class stayed (bit 4; a hook in front of SetPriorityClass alone is
    -- gone past, below it): what holds it, as far as xiperf can tell; short: the level alone. Bits by arithmetic:
    -- Windower's Lua has no bit library.
    local function held_by(short)
        local w = N.priority_held();
        if (math.floor(w / 4) % 2 ~= 1) then return nil; end
        local at = PRIORITY_NOW[N.priority_now()] or '?';
        if (short) then return ('Windows keeps it at %s'):format(at); end
        local by = (w % 2 == 1) and 'the game was started in a Windows job that sets it' or 'something outside xiperf holds it';
        return ('Windows keeps it at %s; %s'):format(at, by);
    end
    function act.priority(level, nosave)
        if (level == nil or level == '') then
            local h = held_by();
            if (h ~= nil) then return 'CPU priority: ' .. h .. '.'; end
            return ('CPU priority: %s. Type %s priority normal, above or high.'):format(st.priority and PRIORITY_SAID[st.priority] or 'as it was before xiperf', XP);
        end
        if (PRIORITY[level] == nil) then return 'Priority takes normal, above or high.'; end
        local r = N.priority(PRIORITY[level]);
        if (r == -1) then return 'Couldn\'t change the CPU priority: ' .. (held_by() or 'Windows refused') .. '.'; end
        if (r ~= 1 and r ~= 2) then   -- (2: set past a hook in front of SetPriorityClass, 2.49)
            return 'Couldn\'t change the CPU priority: Windows refused.';
        end
        st.priority = level;
        if (nosave) then return ''; end
        local c = read_cfg(); c.priority = level; save_cfg(c);
        return ('CPU priority: %s (remembered).'):format(PRIORITY_SAID[level]);
    end
    -- The game's x87 code run as SSE2 (src/x87.c): 'auto' (the default: exact on a Mac, where x87 code is slow, off
    -- everywhere else, where exact is the slower one), 'off', 'exact' or 'fast', remembered; nosave: for /xp off and on.
    local X87 = { off = 0, exact = 1, fast = 2 };
    local X87_STATE = { [0] = 'off', 'starting', 'starting', 'in use', 'off: the game\'s FPU mode changed', 'off: it could not be made' };
    local mac = N.mac() == 1;
    local function x87_is(mode) if (mode == 'auto') then return mac and 'exact' or 'off'; end return mode; end
    local function x87_said(mode)
        if (mode ~= 'auto') then return mode; end
        return mac and 'auto, exact on this Mac' or 'auto, off here: this isn\'t a Mac';
    end
    function act.x87(mode, nosave)
        if (mode == nil or mode == '') then return ('x87 code: %s. Type %s x87 auto, off, exact or fast.'):format(x87_said(st.x87 or 'off'), XP); end
        if (mode ~= 'auto' and X87[mode] == nil) then return 'x87 takes auto, off, exact or fast.'; end
        local is = x87_is(mode);
        local r = N.x87(X87[is]);
        not_ready.x87 = (r == -2 or (r == 0 and is ~= 'off')) or nil;
        if (not_ready.x87) then return 'Couldn\'t switch the x87 code yet: the game isn\'t ready. Try again in a moment.'; end
        if (r == -1) then
            st.x87 = 'off'; st.x87_why = 'VanaCore is loaded, and changes the game\'s code itself';
            return 'x87 code: off here. VanaCore is loaded, and changes the game\'s code itself.';
        end
        if (r == 0) then return 'Couldn\'t switch the x87 code off. Try again.'; end
        st.x87 = mode; st.x87_why = nil; st.x87_seen = nil;
        if (nosave) then return ''; end
        local c = read_cfg(); c.x87 = mode; save_cfg(c);
        if (is == 'off') then return ('x87 code: %s (remembered).'):format(x87_said(mode)); end
        return ('x87 code: %s (remembered). In use in a few seconds.%s'):format(x87_said(mode), mac and '' or ' It is for Macs: on a PC exact is slower than the game\'s own.');
    end
    -- what it is doing, in a few words; nil while it is off and nothing is wrong
    local function x87_now()
        if (st.x87 == nil or x87_is(st.x87) == 'off') then return nil; end
        local x = N.x87_stats(16);
        if (x[1] == 3) then return ('%s, %d functions'):format(x87_is(st.x87), x[2]); end
        if (x[1] == 1 or x[1] == 2) then return x87_is(st.x87) .. ', starting'; end
        return X87_STATE[x[1]] or '?';
    end
    function act.glare(on)
        local r = N.glare(on);
        if (r == -1) then   -- (the game's device isn't a d3d8.dll's: a renderer's own, VanaCore's D3D11 or D3D12)
            aside.glare = true;
            return nope('glare', 'the game draws through a renderer\'s own Direct3D 8 here (as VanaCore\'s D3D11 and D3D12), which handles the lights its own way: the fix would only slow it; it stays off.',
                'the game draws through a renderer\'s own Direct3D 8 here, where it would only slow the game');
        end
        if (r ~= 1) then return not_found('glare'); end
        st.glare = on;
        return on and 'Light glare: on, read without waiting.' or 'Light glare: off, read the game\'s way.';
    end
    function act.buffers(on)
        if (N.vb(on) ~= 1) then return not_found('buffers'); end
        st.buffers = on;
        return on and 'Model buffers: on, made without waiting.' or 'Model buffers: off, made the game\'s way.';
    end
    function act.sse(on)
        local r = N.sse(on);
        not_ready.sse = r == -2 or nil;
        if (r == -2) then return not_yet('sse'); end
        if (r == 0) then return not_found('sse'); end
        if (r == -1) then return nope('sse', 'This CPU has no SSE; nothing changed.', 'this CPU has no SSE'); end
        st.sse = on;
        return on and 'SSE skinning: on.' or 'SSE skinning: off, the game\'s x87 code.';
    end
    function act.skin(on)
        local r = N.skin(on);
        if (r == -1) then   -- (a renderer's own Direct3D 8, VanaCore's D3D11 or D3D12: its locks hand out ordinary memory already)
            aside.skin = true;
            return nope('skin', 'the game draws through a renderer\'s own Direct3D 8 here (as VanaCore\'s D3D11 and D3D12), whose buffers are ordinary memory already: the copy would only slow it; it stays off.',
                'the game draws through a renderer\'s own Direct3D 8 here, where it would only slow the game');
        end
        if (r ~= 1) then return not_found('skin'); end
        st.skin = on;
        return on and 'Skinned vertices: on, made in ordinary memory, then copied in one pass.' or 'Skinned vertices: off, written straight into the game\'s buffers.';
    end
    function act.shadows(on)
        if (N.shadows(on) ~= 1) then return not_found('shadows'); end
        st.shadows = on;
        return on and 'Character shadows: on, made only from the ground they fall on.' or 'Character shadows: off, made from all the ground around, as the game does.';
    end
    function act.login(on)
        if (N.loginwait(on) ~= 1) then return not_found('login'); end
        st.login = on;
        return on and 'Login wait: on, the game logs in as soon as its fade to black is done.' or 'Login wait: off, the black screen held in 60-frame steps first, as the game does.';
    end
    function act.pads(on)
        local r = N.pads(on);
        if (r == 0) then return not_found('pads'); end
        if (r == -1) then return nope('pads', 'this Windows has no device notifications (Windows 8 and later have them); nothing changed.', 'it needs Windows 8 or later'); end
        st.pads = on;
        return on and 'Gamepad search: on, only when a device comes or goes.' or 'Gamepad search: off, every 1.5 s while missing, as the game does.';
    end
    function act.net(on)
        if (N.net(on) ~= 1) then
            aside.net = N.wine() == 1 or nil;   -- (Wine's GetIfTable has no room at its start for the jump Windows' has)
            if (aside.net) then return nope('net', 'it takes over Windows\' GetIfTable, and Wine\'s can\'t be taken over that way; nothing changed.', 'it takes over a function of Windows\' own, and Wine\'s can\'t be taken over that way'); end
            return nope('net', 'Windows\' GetIfTable cannot be hooked here; nothing changed.', 'Windows\' network table can\'t be reached here');
        end
        st.net = on;
        return on and 'Network numbers: on, from a copy.' or 'Network numbers: off, asked of Windows each time.';
    end
    -- Ashita's addons plugin: its per-draw events looked for only while an addon has a handler (Ashita only)
    function act.events(on)
        local r = N.events(on);
        if (r == -1) then aside.events = true; return nope('events', 'Ashita\'s addons plugin is not in this game (it is Ashita\'s, not Windower\'s); nothing changed.', 'it is for Ashita\'s addons'); end
        -- (not found: Ashita changed its plugin, perhaps to skip these itself (AshitaXI/Ashita#78): stepped aside, not a fault)
        if (r == 0) then aside.events = true; return nope('events', 'Ashita\'s addons plugin changed (perhaps doing this itself); nothing changed.', 'this Ashita\'s addons plugin changed'); end
        st.events = on;
        return on and 'Addon draw events: on, given to Ashita\'s addons only while one has a handler.' or 'Addon draw events: off, every draw given to Ashita\'s addons, as Ashita does.';
    end
    -- `/xiperf report`: each fix's state and what each has done, with the loader's part (on Ashita the suite's
    -- xireport.lua: the versions, the game's build, Windows or Wine, the CPU, which Direct3D 8; no paths or names).
    local FIXES = { 'encoder', 'compression', 'reuse', 'blocks', 'glare', 'buffers', 'sse', 'skin', 'shadows', 'net', 'pads', 'events', 'login' };
    function A.report_lines()
        local s = N.stats(10);
        local lines = {};
        for _, k in ipairs(FIXES) do
            local state = known[k] == false and ((aside[k] and 'stepped aside: ' or 'did not take: ') .. (why[k] or '?')) or (st[k] and 'on' or 'off');
            lines[#lines + 1] = ('%s: %s'):format(k, state);
        end
        lines[#lines + 1] = ('priority: %s (Windows says %s%s)'):format(st.priority or 'not set', ({ [0] = 'another', 'normal', 'above normal', 'high' })[N.priority_now()] or '?',
            (N.priority_hook() ~= '' and ('; SetPriorityClass hooked in ' .. N.priority_hook()) or '')
            .. (N.priority_held() % 2 == 1 and '; a job fixes it' or '')
            .. (math.floor(N.priority_held() / 4) % 2 == 1 and '; the last change did not take' or ''));
        lines[#lines + 1] = ('address space: %.0f of %.0f MB; long frames: %d'):format(s[5], s[6], N.long_frames());
        lines[#lines + 1] = ('threads: %s'):format(A.watch_line() or 'the stall log is off');
        lines[#lines + 1] = ('x87: %s%s; %s'):format(x87_said(st.x87 or 'off'), st.x87_why and (' (' .. st.x87_why .. ')') or '', x87_now() or 'off');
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
        local g = N.glare_stats(10);
        lines[#lines + 1] = ('glare counts: %d lights read in all, %d new lights; characters and doors: %d of 2 calls marked, %d checks, %d new drawn at once')
            :format(g[2], g[5], g[6], g[8], g[9]);
        local v = N.vb_stats(5);
        lines[#lines + 1] = ('buffers counts: %d locks, %d without waiting'):format(v[1], v[2]);
        lines[#lines + 1] = ('encoder counts: blocks DXT1 %d, DXT3 %d, DXT5 %d; bump maps %d texels'):format(s[0], s[1], s[2], s[8]);
        if (N.device_note) then lines[#lines + 1] = N.device_note(); end
        -- and what /xp status all says (the counters and timings left out of /xp status)
        lines[#lines + 1] = 'status all:';
        for _, l in ipairs(A.status_all_lines()) do lines[#lines + 1] = '  ' .. l; end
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
        return table.concat(parts, '; ') .. (draw == 0 and ', the drawing thread seen only with the state-block guard on' or '');
    end
    function act.report() return host.report(A.report_lines()); end
    -- (the stall log and the profile pause the game's thread about once a millisecond; on a Mac that can lose the x87
    -- values it holds: a sampler that works the same way crashed the game there in 2 of 7 runs of 10 s, 2026-12-15)
    local NOT_ON_MAC = 'It pauses the game\'s thread to look at it, which can crash the game there.';
    function act.sampler(on, ms)
        N.sampler_stop();
        st.sampler = false;
        if (not on) then return 'Stall log: off.'; end
        if (mac) then return ('Stall log: off on a Mac. %s'):format(NOT_ON_MAC); end
        local note;
        ms, note = number_arg(ms ~= nil and tostring(ms) or nil, st.sample_ms or 50, 5, 10000, 'ms', XP .. ' sample', 'off');
        if (ms == nil) then return note; end
        if (N.sampler_start(log, ms) ~= 1) then return 'Couldn\'t start the stall log.'; end
        st.sampler = true; st.sample_ms = ms;
        return ('Stall log: frames over %d ms%s, to stalls.log.'):format(ms, note);
    end
    local function file_of(p) return (tostring(p):match('[^\\/]+$')); end   -- (a file's name alone: no paths in chat)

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
        secs, note = number_arg(secs, 30, 1, 60, 's', XP .. ' profile');
        if (secs == nil) then return note; end
        if (mac) then return 'The profile doesn\'t run on a Mac. ' .. NOT_ON_MAC; end
        if (prof.running) then return 'A profile is already running.'; end
        if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
        local p = ('%s\\profile_%s.txt'):format(dir, os.date('%Y%m%d_%H%M%S'));
        if (N.profile(p, secs * 1000) ~= 0) then return 'A profile is already running.'; end
        prof.running = true; prof.path = p; prof.ends = now() + secs;
        return ('Profiling the game for %d s%s, to %s.'):format(secs, note, file_of(p));
    end
    -- the profile's chat line when done: its frames line's rate, median and worst (the file has the rest)
    local function profile_said(summary, path)
        for _, l in ipairs(summary) do
            local fps, med, worst = l:match('^frames: %d+, ([%d%.]+) fps; median ([%d%.]+) ms.-max ([%d%.]+)');
            if (fps ~= nil) then
                return ('Profile done: %s fps, median frame %s ms, the worst %s ms. In full: %s.'):format(fps, med, worst, file_of(path));
            end
        end
        return ('Profile done. In full: %s.'):format(file_of(path));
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
        if (at.running) then return 'The addon test is already running. Type ' .. XP .. ' addons stop to stop it.'; end
        if (bench.running or prof.running) then return 'Wait for the profile or the benchmark to finish first.'; end
        local note;
        secs, note = number_arg(secs, 5, 3, 60, 's', XP .. ' addons');
        if (secs == nil) then return note; end
        local list = names or at.names();
        if (names ~= nil) then   -- (named: each must be one loaded, or in the startup script when the loader cannot list them)
            local have, missing = {}, {};
            for _, n in ipairs(at.names()) do have[n:lower()] = true; end
            if (next(have) ~= nil) then
                for _, n in ipairs(names) do if (not have[n:lower()]) then missing[#missing + 1] = n; end end
            end
            if (#missing > 0) then
                return ('No loaded addon called %s. %s'):format(table.concat(missing, ', '), host.list_hint or '');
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
        -- in the chat, one line: the three that cost the most, past their noise (the file has every addon)
        local top = {};
        for _, r in ipairs(rows) do
            if (#top < 3 and r.save > r.spread and r.save > 0) then top[#top + 1] = ('%s %.2f ms'):format(r.name, r.save); end
        end
        say(#top == 0 and ('Addon test done: no addon costs more than the noise. In full: %s.'):format(file_of(p))
            or ('Addon test done. The most a frame: %s. In full: %s.'):format(table.concat(top, ', '), file_of(p)));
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
    local BENCH_FIXES = { 'encoder', 'reuse', 'glare', 'buffers', 'sse', 'skin', 'shadows', 'net', 'pads', 'events' };
    function bench.set(on)
        for _, k in ipairs(bench.keep) do act[k](on, true); end   -- (not remembered: only for the benchmark)
        bench.on = on; bench.t0 = now(); bench.c0 = nil;
    end
    function act.bench(secs)
        if (bench.running) then return 'The benchmark is already running. Type ' .. XP .. ' bench stop to stop it.'; end
        if (at.running or prof.running) then return 'Wait for the profile or the addon test to finish first.'; end
        local note;
        secs, note = number_arg(secs, 60, 20, 600, 's', XP .. ' bench', 'stop');
        if (secs == nil) then return note; end
        secs = math.floor(secs / (2 * BENCH_PHASE) + 0.5) * 2 * BENCH_PHASE;
        local keep = {};
        for _, k in ipairs(BENCH_FIXES) do if (st[k] and known[k] ~= false) then keep[#keep + 1] = k; end end
        if (#keep == 0) then return 'No fixes are on to compare.'; end
        bench.keep = keep; bench.secs = secs; bench.ends = now() + secs; bench.out = nil;
        bench.half = { [true] = { ms = {}, cpu = 0, n = 0 }, [false] = { ms = {}, cpu = 0, n = 0 } };
        bench.running = true;
        bench.set(true);
        return ('Benchmark for %d s%s: the fixes on and off every %d s. Keep doing the same thing; a busy town is best.')
            :format(secs, note, BENCH_PHASE);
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
        return 'Benchmark stopped. The fixes are back on.';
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
        -- in the chat, the verdict alone (the file and the window have the rows)
        if (on == nil or off == nil) then say(('Benchmark done: too few frames to compare. In full: %s.'):format(file_of(p))); return; end
        say(('Benchmark done. With the fixes on: frame rate %+.1f%%, 1%% low %+.1f%%, game CPU time %+.2f ms a frame. In full: %s.')
            :format(100 * (on.fps / off.fps - 1), 100 * (on.low / off.low - 1), on.cpu - off.cpu, file_of(p)));
        if (on.fps > 0 and math.abs(on.fps - off.fps) / on.fps < 0.01) then say('The frame rate is probably capped, so the CPU time shows what is saved.'); end
    end

    -- The live readout: frame times measured each frame (a ring of the last FT_N: 5 s at up to 240 fps), and the
    -- fixes' counts.
    local FT_N = 1200;
    local ft_t, ft_ms, ft_i, ft_n = {}, {}, 0, 0;
    local x87_look = nil;   -- (when the x87 conversion is looked at next)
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
        local s, g, tp, v = N.stats(10), N.glare_stats(10), N.texpool_stats(10), N.vb_stats(5);
        return { fps = n, worst = worst, lights = g[1], reused = tp[2], made = tp[1], vb_fast = v[2], vb_asked = v[1],
                 as_used = s[5], as_total = s[6] };
    end

    -- `/xp status all`: everything for a bug report or a diagnosis (each fix's counters, timings, the threads sampled),
    -- after the first line; the report has these too. Each line a short `label: values` fragment, the labels the
    -- settings window's; none over about 100 characters (a long one is split, no value dropped).
    function A.status_all_lines()
        local out = {};
        local function say(l) out[#out + 1] = l; end
        local function onoff(v) return v == 1 and 'on' or 'off'; end
        local s = N.stats(10);
        local fps, worst = frames();
        say(('frames: %d fps, slowest in 5 s %.0f ms, %d long ones logged'):format(fps, worst, N.long_frames()));
        say(('faster texture encoder: %s, blocks DXT1 %d, DXT3 %d, DXT5 %d in %.1f ms'):format(onoff(s[4]), s[0], s[1], s[2], s[3]));
        say(('  bump maps: %d texels in %.1f ms'):format(s[8], s[9]));
        say(('texture compression: %s, address space %.0f of %.0f MB'):format(s[7] == 1 and 'off' or 'on', s[5], s[6]));
        local wl = A.watch_line();
        if (wl ~= nil) then for part in (wl .. '; '):gmatch('(.-); ') do say('threads: ' .. part); end end
        local g = N.glare_stats(10);
        say(('light glare: %s, %d read last frame, %d in all, %d new lights%s'):format(onoff(g[0]), g[1], g[2], g[5],
            g[3] ~= 0 and (', last passed on: reason %d, formats %d'):format(g[3], g[4]) or ''));
        say(('  characters and doors: %d checks last frame, %d in all, %d new drawn at once, %d of 2 calls marked'):format(g[7], g[8], g[9], g[6]));
        local t = N.texpool_stats(10);
        say(('reuse textures: %s, %d made, %d handed back, %d kept, %d let go of, %d not the game\'s'):format(onoff(t[0]), t[1], t[2], t[3], t[4], t[7]));
        say(('  kept now: %d, %.1f of %.0f MB%s'):format(t[5], t[6], t[8], t[9] == 1 and ', none while the address space is low' or ''));
        local b = N.sbguard_stats(12);
        say(('state-block guard: %s, %d blocks, %d objects held now, %d references taken in all'):format(onoff(b[0]), b[1], b[2], b[3]));
        local h = held_by();
        say('CPU priority: ' .. (h ~= nil and h:gsub('; ', ', ') or (st.priority and PRIORITY_SAID[st.priority] or 'as it was before xiperf')));
        local v = N.vb_stats(5);
        say(('model buffers: %s, %d locks, %d without waiting'):format(onoff(v[0]), v[1], v[2]));
        local n = N.net_stats(4);
        local x = N.sse_stats(2);
        say(('SSE skinning: %s%s'):format(onoff(x[0]), x[0] == 1 and (x[1] == 0 and ', the game had not found SSE, an AMD CPU' or ', the game had found it too') or ''));
        local k = N.skin_stats(5);
        say(('skinned vertices: %s, %d characters, %d vertices in %.0f ms, %d the game\'s way'):format(onoff(k[0]), k[1], k[2], k[3], k[4]));
        local h = N.shadows_stats(4);
        say(('character shadows: %s, %d of %d ground meshes passed over, %d triangles not made'):format(onoff(h[0]), h[2], h[1], h[3]));
        local p = N.pads_stats(4);
        say(('gamepad search: %s, %d searches made, %d passed as nothing came or went, %d device changes'):format(onoff(p[0]), p[1], p[2], p[3]));
        say(('login wait: %s'):format(onoff(N.loginwait_stats(1)[0])));
        say(('network numbers: %s, %d calls answered from a copy, %d asked of Windows, %d refreshes'):format(onoff(n[0]), n[1], n[2], n[3]));
        if (host.name == 'ashita') then
            local e = N.events_stats(5);
            say(('addon draw events: %s, %d draws skipped (no addon handled them), %d passed on, %d checks'):format(onoff(e[0]), e[1], e[2], e[3]));
        end
        local f = N.x87_stats(16);
        say(('x87 code: %s%s%s'):format(x87_said(st.x87 or 'off'), x87_now() ~= nil and (', ' .. X87_STATE[f[1]]) or '', st.x87_why and (', ' .. st.x87_why) or ''));
        if (f[11] > 0) then
            say(('  %d of %d functions in use, %d of %d x87 instructions converted'):format(f[2], f[3], f[4], f[5]));
            say(('  left to the game: %d for a pattern (%d read), %d changed since'):format(f[6], f[7], f[9]));
            say(('  made %d times, the last in %.0f ms, FPU in %s precision'):format(f[11], f[10], f[12] == 1 and 'single' or 'double'));
            say(('  paused %d times for a DLL coming or going%s'):format(f[8], (f[0] == 0 or f[14] == 1) and '' or ' (none can be seen here)'));   -- (off: not looked for)
        end
        for _, k in ipairs(FIXES) do
            if (known[k] == false) then say(('%s: %s'):format(lc(NAME[k]), aside[k] and 'stepped aside' or 'did not take')); say('  ' .. (why[k] or '?'):gsub('; ', ', '):gsub('%.$', '')); end
        end
        if (prof.running) then say(('profile: running, %d s left'):format(math.max(0, math.ceil(prof.left())))); end
        if (bench.running) then say(('benchmark: running, %d s left'):format(math.ceil(bench.left()))); end
        if (at.running) then say('addon test: ' .. at.status()); end
        return out;
    end

    -- `/xp status`: the first line, then a line each only for what a player would act on or ask about (the suite's
    -- status spec): the frames, what is on, the stall log while it runs, what isn't working and why, what is running.
    -- A hint (Type ...) only where something is off or wrong.
    local waiting_for = nil;   -- (the switches load is still trying again: a function, set below)
    -- a list in words: 'a', 'a and b', 'a, b and c'
    local function words(l)
        if (#l < 2) then return l[1] or ''; end
        return table.concat(l, ', ', 1, #l - 1) .. ' and ' .. l[#l];
    end
    local function sentence(t) return t:sub(1, 1):upper() .. t:sub(2) .. '.'; end
    function A.status_lines(all)
        -- (first, the build running and since when: install.ps1 stamps the entry with this checkout's build, so a picture
        -- or measurement of a fix can be checked against the build that has it)
        local out = { ('%s, loaded at %s.'):format(host.version, st.loaded_at or '?') };
        if (all) then
            for _, l in ipairs(A.status_all_lines()) do out[#out + 1] = l; end
            return out;
        end
        local fps, worst = frames();
        out[#out + 1] = ('%d fps. Slowest frame in 5 s: %.0f ms.'):format(fps, worst);
        local waits = waiting_for and waiting_for() or {};
        if (A.all_off()) then
            out[#out + 1] = ('Off. Type %s on to switch it on.'):format(XP);
        else
            -- (fixes that did not take or are still being tried are left out here: their own lines say so)
            local on, off = {}, {};
            for _, k in ipairs(FIXES) do
                if (known[k] ~= false and not waits[k]) then
                    if (st[k]) then on[#on + 1] = lc(NAME[k]); else off[#off + 1] = lc(NAME[k]); end
                end
            end
            if (#on == 0) then out[#out + 1] = 'On: no fix.';
            elseif (#off == 0) then out[#out + 1] = 'On: every fix.';
            elseif (#on < #off) then out[#out + 1] = ('On: only %s.'):format(words(on));
            else out[#out + 1] = ('On: every fix but %s.'):format(words(off)); end
        end
        for _, k in ipairs(FIXES) do
            if (known[k] == false) then out[#out + 1] = ('%s: %s. %s'):format(aside[k] and 'Off here' or 'Not working', lc(NAME[k]), sentence(why_short[k] or '?')); end
        end
        local wait = {};
        for _, k in ipairs(FIXES) do if (known[k] ~= false and waits[k]) then wait[#wait + 1] = lc(NAME[k]); end end
        if (#wait > 0) then out[#out + 1] = ('Not on yet: %s. Waiting for the game.'):format(words(wait)); end
        local h = held_by(true);
        if (h ~= nil) then out[#out + 1] = ('CPU priority: %s.'):format(h); end
        local x = x87_now();
        if (x ~= nil) then out[#out + 1] = ('x87 code: %s.'):format(x); end
        local s = N.stats(10);
        if ((s[6] or 0) > 0 and (s[5] or 0) / s[6] > 0.85) then
            out[#out + 1] = ('Memory nearly full. Type %s compression on.'):format(XP);
        end
        if (prof.running) then out[#out + 1] = ('Profile: %d s left.'):format(math.max(0, math.ceil(prof.left())));
        elseif (bench.running) then out[#out + 1] = ('Benchmark: %d s left.'):format(math.ceil(bench.left()));
        elseif (at.running) then out[#out + 1] = ('Addon test: about %d s left.'):format(math.max(0, math.ceil(at.ends_all - now()))); end
        return out;
    end
    function A.status(all) for _, l in ipairs(A.status_lines(all)) do say(l); end end

    -- `/xiperf mark <label>`: a timestamped label in marks.log, so frame captures can be matched to settings.
    local function mark(label)
        local w, e = N.draw_distance();
        local line = ('%s\t%s\tworld=%s\tentity=%s\n'):format(os.date('%Y-%m-%d %H:%M:%S'), label, tostring(w), tostring(e));
        local f = io.open(dir .. '\\marks.log', 'a');
        if (f ~= nil) then f:write(line); f:close(); end
        say(('Marked "%s" in marks.log: draw distance %s, entities %s.'):format(label, tostring(w), tostring(e)));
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

    -- What loading could not switch yet (not_ready), tried again 1 s on, then 2, 4 ... 64 s after each try (about two
    -- minutes in all); what is still not ready then, or did not take, is said in one line (one that takes says nothing:
    -- the load line said "on"). Dropped when that switch is used meanwhile (its command, /xp off or on).
    local retry = nil;   -- { list = { { key, on, short } }, at = when, gap = s }
    waiting_for = function ()   -- (for /xp status: the keys still tried again)
        local w = {};
        if (retry ~= nil) then for _, r in ipairs(retry.list) do w[r.key] = true; end end
        return w;
    end
    local function retry_later(key, on, short)
        retry = retry or { list = {}, gap = 1, at = now() + 1 };
        retry.list[#retry.list + 1] = { key = key, on = on, short = short };
    end
    local function cancel_retry(key)   -- (nil: all)
        if (retry == nil) then return; end
        for i = #retry.list, 1, -1 do if (key == nil or retry.list[i].key == key) then table.remove(retry.list, i); end end
        if (#retry.list == 0) then retry = nil; end
    end
    -- the switches as the settings window uses them: as a command does, a retry waiting for that switch is dropped
    A.ui_act = setmetatable({}, { __index = function (_, key)
        return function (...) cancel_retry(key); return act[key](...); end
    end });
    local function retry_now()
        local left, gap = {}, retry.gap * 2;
        local failed = {};
        for _, r in ipairs(retry.list) do
            local msg = act[r.key](r.on, true);
            if (st[r.key] == r.on) then   -- (on now: nothing to say)
            elseif (not_ready[r.key] and gap <= 64) then left[#left + 1] = r;
            elseif (not_ready[r.key]) then failed[#failed + 1] = r.short;
            else say(msg); end
        end
        if (#failed > 0) then
            say(('Not working: %s. The game wasn\'t ready in 2 minutes. Type %s on to try again.'):format(table.concat(failed, ', '), XP));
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
        st.loaded_at = os.date('%H:%M');   -- (for /xp status)
        remove_old_dlls();
        local c = read_cfg();
        local failed = {};
        local function try(key, on)   -- (what did not take is said, on or off; what was not ready, tried later)
            act[key](on);
            if (st[key] == on) then
            elseif (not_ready[key]) then retry_later(key, on, lc(NAME[key]));
            elseif (not aside[key]) then failed[#failed + 1] = lc(NAME[key]); end
        end
        if (c.blocks) then try('blocks', true); else st.blocks = false; end   -- (first: before the game makes blocks)
        try('encoder', true);
        if (not c.compression) then
            try('compression', false);
            if (st.compression == nil) then st.compression = true; end   -- (not turned off: the game compresses as ever)
        else st.compression = true; end
        try('glare', true);
        try('buffers', true);
        try('net', true);
        try('sse', true);
        try('skin', true);
        try('shadows', true);
        try('pads', true);
        try('login', true);
        if (host.name == 'ashita') then try('events', true); else act.events(true); end   -- (Windower: stepped aside, said in status)
        if (c.reuse) then try('reuse', true); else st.reuse = false; end
        act.priority(c.priority, true);   -- (the remembered priority)
        if (st.priority ~= c.priority) then failed[#failed + 1] = 'CPU priority'; end
        act.x87(c.x87, true);             -- (last: the copies are made of the game's code with the fixes in)
        if (not_ready.x87) then retry_later('x87', c.x87, 'x87 code'); end
        act.sampler(true, 50);
        if (not st.sampler and not mac) then failed[#failed + 1] = 'stall log'; end
        -- one line; what is still being tried says nothing unless it never takes (retry_now)
        say(('%s on. %s'):format(host.version, host.settings_hint or ''));
        if (#failed > 0) then
            say(('Not working: %s. Type %s status for why.'):format(table.concat(failed, ', '), XP));
        end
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
        N.x87(0);            -- (first: the fixes below put the game's own code back)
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
        N.skin(false);
        N.shadows(false);
        N.pads(false);
        N.loginwait(false);
        N.events(false);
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
        -- (the x87 conversion gone off by itself: said once)
        if (st.x87 ~= nil and x87_is(st.x87) ~= 'off' and t >= (x87_look or 0)) then
            x87_look = t + 2;
            local s = N.x87_stats(16)[1];
            if ((s == 4 or s == 5) and st.x87_seen ~= s) then st.x87_seen = s; say(('x87 code: %s. Type %s x87 %s to try again.'):format(X87_STATE[s], XP, st.x87)); end
        end
        if (prof.running and prof.left() <= 0 and N.profile_busy() == 0) then
            prof.running = false;
            prof.summary = summarize(prof.path);
            if (not ui_open) then say(profile_said(prof.summary, prof.path)); end
        end
    end

    -- `/xp off`: every fix off (the game as without xiperf: its own encoder, compression, its waits), the stall log
    -- too; what is remembered is not changed. `/xp on` puts back what was on before (or every fix, after a reload).
    local all_was = nil;
    local ALL_GAME_WAY = { encoder = false, compression = true, reuse = false, blocks = false, glare = false, buffers = false, sse = false, skin = false, shadows = false, net = false, pads = false, events = false, login = false };
    function act.all(on)
        if (bench.running or at.running) then return 'Stop the benchmark or the addon test first.'; end
        cancel_retry();
        if (not on) then
            if (all_was ~= nil) then return 'xiperf is already off. Type ' .. XP .. ' on to switch it on.'; end
            all_was = { sampler = st.sampler };
            for k, v in pairs(ALL_GAME_WAY) do
                all_was[k] = st[k];
                if (known[k] ~= false and st[k] ~= v) then act[k](v, true); end
            end
            if (st.sampler) then act.sampler(false); end
            all_was.x87 = st.x87;
            act.x87('off', true);
            all_was.priority = st.priority;
            if (st.priority and st.priority ~= 'normal') then N.priority(0); st.priority = nil; end   -- (as it was before xiperf)
            return 'xiperf off: the game runs as without it. Type ' .. XP .. ' on to switch it back on.';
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
        act.x87(was.x87 or c.x87, true);
        if (was.sampler ~= false and not st.sampler) then act.sampler(true); end
        act.priority(was.priority or c.priority, true);
        return 'xiperf on: the fixes are back as they were.';
    end
    function A.all_off() return all_was ~= nil; end   -- (for /xp status)

    -- one line of the main commands, and where the rest are (the README's Commands)
    function A.help()
        return (host.name == 'ashita' and (XP .. ' opens the settings; ' .. XP) or (XP .. ' takes'))
            .. ' on, off, status, report, priority, bench, profile' .. (host.name == 'ashita' and '' or ('; each fix by name, e.g. ' .. XP .. ' glare off'))
            .. '. Every command is in the README\'s Commands.';
    end
    --[[ A command after /xiperf or /xp: args (the words, as typed: args[1] the command's own word), line (the whole
    * line, for a mark's label). Returns false for none given (the loader then opens its window, or says the list). --]]
    function A.command(args, line)
        local a2 = (args[2] or ''):lower();
        local a3 = (args[3] or ''):lower();
        if (a2 == '') then return false; end
        if (a2 == 'status') then
            if (a3 == '' or a3 == 'all') then A.status(a3 == 'all'); else say(('%s status takes all, or nothing.'):format(XP)); end
        elseif (a2 == 'off' or a2 == 'on') then say(act.all(a2 == 'on'));
        elseif (NAME[a2] ~= nil) then
            -- every switch alike: on or off after it, nothing for what it is now, anything else refused
            if (a3 == 'on' or a3 == 'off') then cancel_retry(a2); say(act[a2](a3 == 'on'));
            elseif (a3 == '') then say(('%s: %s. Type %s %s on or off.'):format(NAME[a2], st[a2] and 'on' or 'off', XP, a2));
            else say(('%s %s takes on or off.'):format(XP, a2)); end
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
        elseif (a2 == 'x87') then cancel_retry('x87'); say(act.x87(a3));
        elseif (a2 == 'report') then say(act.report());
        elseif (a2 == 'bench') then say(a3 == 'stop' and bench.stop() or act.bench(args[3]));
        elseif (a2 == 'mark') then mark((line or ''):match('^%S+%s+%S+%s+(.+)$') or 'unnamed');
        elseif (a2 == 'help') then say(A.help());
        else say(('"%s" isn\'t a command. %s'):format(args[2], A.help())); end
        return true;
    end

    return A;
end

return X;
