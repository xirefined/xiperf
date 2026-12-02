--[[
* xireport - what a bug report needs, for '/<addon> report': saved to report.txt in the addon's folder and put on the
* clipboard, to paste into a GitHub issue. The same file ships with every addon of the suite (xihdui, xiperf, ximap,
* xirange, imguiscale); each addon has its own Lua state, so the copies never meet. Nothing is sent anywhere.
*
* It says: the addon's version and its own lines (its status), Ashita's version, the game's build, Windows' (or Wine's)
* version, the CPU, which Direct3D 8 the game runs on (and what that loaded), which of the suite's DLLs are loaded
* and which addons Ashita has loaded,
* the addon's last warnings, and the last errors in Ashita's log. No paths, no Windows user name, no character name:
* every line is scrubbed of them before it is written (a path becomes <path>, your name <you>).
*
*   local report = require 'xireport';
*   report.note(msg)                                -- in the addon's warn(): kept for the next report (the last 10)
*   report.run({ name = 'xihdui', short = 'xh', version = addon.version, dir = addon.path, lines = { ... } })
*                                                   -- returns what to say in the chat
--]]

local ffi = require('ffi');

local M = {};

local NOTES = 10;                -- the addon's warnings kept
local ERRORS = 5;                -- Ashita's log's error lines said
local notes = {};

-- each declared apart: one the addon has declared already leaves the others in place
for _, d in ipairs({
    'typedef struct { uint32_t size, major, minor, build, platform; uint16_t csd[128]; } XIREP_OSVER;',
    'void* GetModuleHandleA(const char* name);',
    'uint32_t GetModuleFileNameA(void* mod, char* out, uint32_t n);',
    'uint32_t GetSystemDirectoryA(char* out, uint32_t n);',
    'void* GetCurrentProcess(void);',
    'int K32EnumProcessModules(void* proc, void** mods, uint32_t bytes, uint32_t* needed);',
    'uint32_t K32GetModuleBaseNameA(void* proc, void* mod, char* out, uint32_t n);',
    'uint32_t GetFileVersionInfoSizeA(const char* path, uint32_t* zero);',
    'int GetFileVersionInfoA(const char* path, uint32_t zero, uint32_t n, void* out);',
    'int VerQueryValueA(const void* block, const char* sub, void** out, uint32_t* len);',
    'long RegGetValueA(void* key, const char* sub, const char* value, uint32_t flags, uint32_t* type, void* data, uint32_t* n);',
    'long RtlGetVersion(XIREP_OSVER* v);',
    'const char* wine_get_version(void);',
}) do pcall(ffi.cdef, d); end

function M.note(msg)
    notes[#notes + 1] = ('%s %s'):format(os.date('%H:%M:%S'), tostring(msg));
    if (#notes > NOTES) then table.remove(notes, 1); end
end
function M.notes() return notes; end

-- An addon's settings as lines ('size = 120'), sorted: plain values only, tables (colours, positions) as their
-- values in braces, one level deep.
function M.settings(t)
    local out = {};
    local function plain(v) return type(v) == 'string' and ('%q'):format(v) or tostring(v); end
    for k, v in pairs(t or {}) do
        if (type(v) == 'table') then
            local parts = {};
            for i, x in ipairs(v) do parts[i] = type(x) == 'table' and '{...}' or plain(x); end
            local n = 0;
            for _ in pairs(v) do n = n + 1; end
            out[#out + 1] = n > #parts and ('%s = { %d entries }'):format(tostring(k), n)   -- (keyed: zones, say)
                or ('%s = { %s }'):format(tostring(k), table.concat(parts, ', '));
        elseif (type(v) ~= 'function' and type(v) ~= 'userdata' and type(v) ~= 'cdata') then
            out[#out + 1] = ('%s = %s'):format(tostring(k), plain(v));
        end
    end
    table.sort(out);
    return out;
end

-- Takes out of a line what would say who or where you are: any path, the Windows user name, the character's name.
function M.scrub(s, who)
    s = tostring(s);
    -- (the names first: a Windows name with a space would be cut in two by its path's end, and its tail left)
    for _, k in ipairs({ 'you', 'user' }) do
        local w = who and who[k];
        if (type(w) == 'string' and #w >= 2) then
            local pat = w:gsub('%p', '%%%0'):gsub('%a', function (c) return ('[%s%s]'):format(c:lower(), c:upper()); end);
            s = s:gsub(pat, '<' .. k .. '>');
        end
    end
    -- (a folder's name may have spaces: one is taken when a \ or / comes after the words, before anything a path cannot
    -- hold; the brackets of "Program Files (x86)" with it)
    for _, head in ipairs({ '%a:[\\/]', '\\\\[%w._-]+\\' }) do
        local at = 1;
        while true do
            local i, j = s:find(head, at);
            if (i == nil) then break; end
            local e = j;
            while true do
                local _, n = s:find('^[^\\/:*?"|\'\n;,]*[\\/]', e + 1);
                if (n == nil) then break; end
                e = n;
            end
            local _, n = s:find('^[^%s\'",;()]*', e + 1);
            s = s:sub(1, i - 1) .. '<path>' .. s:sub((n or e) + 1);
            at = i + 6;
        end
    end
    return s;
end

-- The file version and description of a DLL's version resource ('4.3.2.1', 'Ashita Core Hook'), or nil.
local function file_version(path)
    local ver = ffi.load('version');
    local n = ver.GetFileVersionInfoSizeA(path, nil);
    if (n == 0) then return nil; end
    local buf = ffi.new('uint8_t[?]', n);
    if (ver.GetFileVersionInfoA(path, 0, n, buf) == 0) then return nil; end
    local p, len = ffi.new('void*[1]'), ffi.new('uint32_t[1]');
    local v;
    if (ver.VerQueryValueA(buf, '\\', p, len) ~= 0 and len[0] >= 16) then
        local f = ffi.cast('uint32_t*', p[0]);
        v = ('%d.%d.%d.%d'):format(bit.rshift(f[2], 16), bit.band(f[2], 0xffff), bit.rshift(f[3], 16), bit.band(f[3], 0xffff));
    end
    local desc;
    if (ver.VerQueryValueA(buf, '\\VarFileInfo\\Translation', p, len) ~= 0 and len[0] >= 4) then
        local t = ffi.cast('uint16_t*', p[0]);
        local sub = ('\\StringFileInfo\\%04x%04x\\FileDescription'):format(t[0], t[1]);
        if (ver.VerQueryValueA(buf, sub, p, len) ~= 0 and len[0] > 1) then desc = ffi.string(p[0]); end
    end
    return v, desc;
end

local function module_path(name)
    local k = ffi.load('kernel32');
    local h = k.GetModuleHandleA(name);
    if (h == nil) then return nil; end
    local buf = ffi.new('char[260]');
    return k.GetModuleFileNameA(h, buf, 260) > 0 and ffi.string(buf) or nil, h;
end

-- The game: FFXiMain.dll's link time and image size (the same for everyone on one build).
local function game()
    local _, h = module_path('FFXiMain.dll');
    if (h == nil) then return 'FFXiMain.dll not loaded'; end
    local b = ffi.cast('uint8_t*', h);
    local nt = b + ffi.cast('int32_t*', b + 0x3c)[0];
    local stamp = ffi.cast('uint32_t*', nt + 8)[0];
    local size = ffi.cast('uint32_t*', nt + 80)[0];
    return ('FFXiMain.dll linked %s UTC, image 0x%x bytes'):format(os.date('!%Y-%m-%d %H:%M', stamp), size);
end

local function windows()
    local v = ffi.new('XIREP_OSVER');
    v.size = ffi.sizeof(v);
    local nt = ffi.load('ntdll');
    local s = nt.RtlGetVersion(v) == 0 and ('%d.%d build %d'):format(v.major, v.minor, v.build) or '?';
    local ok, w = pcall(function () return ffi.string(nt.wine_get_version()); end);   -- (only Wine's ntdll has it)
    if (ok) then s = s .. '; wine ' .. w; end
    return s;
end

local function cpu()
    local buf, n = ffi.new('char[128]'), ffi.new('uint32_t[1]', 128);
    local r = ffi.load('advapi32').RegGetValueA(ffi.cast('void*', 0x80000002), 'HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0',
        'ProcessorNameString', 2, nil, buf, n);
    local name = r == 0 and (ffi.string(buf):gsub('^%s+', ''):gsub('%s+$', '')) or '';
    return name ~= '' and name or '?';
end

-- Direct3D 8: Windows' own (in its system folder) or a replacement, with the replacement's own name and version.
local function d3d8()
    local path = module_path('d3d8.dll');
    if (path == nil) then return 'not loaded'; end
    local sys = ffi.new('char[260]');
    ffi.load('kernel32').GetSystemDirectoryA(sys, 260);
    sys = ffi.string(sys):lower();
    local s;
    if (#sys > 0 and path:lower():sub(1, #sys + 1) == sys .. '\\') then s = 'Windows\' own';   -- (Wine's too)
    else
        local v, desc = file_version(path);
        s = 'a replacement' .. ((desc or v) and (': ' .. (desc or '?') .. (v and (' ' .. v) or '')) or ' (no version given)');
    end
    for _, m in ipairs({ 'd3d9', 'd3d11', 'd3d12', 'dxgi', 'vulkan-1' }) do
        if (module_path(m .. '.dll') ~= nil) then s = s .. '; ' .. m; end
    end
    return s;
end

-- The suite's DLLs loaded in the game (their names carry their versions), and Ashita's plugins of note.
local SUITE = { 'xihdui', 'xiperf', 'ximap', 'xirange', 'imguiscale', 'xikeys', 'xiwide', 'minimap', 'truefps' };
local function suite()
    local k = ffi.load('kernel32');
    local proc = k.GetCurrentProcess();
    local mods, need = ffi.new('void*[1024]'), ffi.new('uint32_t[1]');
    if (k.K32EnumProcessModules(proc, mods, ffi.sizeof(mods), need) == 0) then return '?'; end
    local found, name = {}, ffi.new('char[260]');
    for i = 0, math.min(1024, need[0] / ffi.sizeof('void*')) - 1 do
        if (k.K32GetModuleBaseNameA(proc, mods[i], name, 260) > 0) then
            local n = ffi.string(name);
            for _, s in ipairs(SUITE) do
                if (n:lower():sub(1, #s) == s) then found[#found + 1] = n; break; end
            end
        end
    end
    table.sort(found);
    return #found > 0 and table.concat(found, ', ') or 'none';
end

-- The addons Ashita has loaded, by name (its addon manager counts from 0 or 1: both read, each name once).
local function addons()
    local am = AddonManager;                    -- (a global of Ashita's own, not one of AshitaCore's)
    local out, seen = {}, {};
    for i = 0, am:Count() do
        local ok, n = pcall(am.Get, am, i);
        if (not ok) then n = nil; end
        if (type(n) == 'string' and n ~= '' and not seen[n:lower()]) then out[#out + 1] = n; seen[n:lower()] = true; end
    end
    table.sort(out, function (a, b) return a:lower() < b:lower(); end);
    return #out > 0 and table.concat(out, ', ') or 'none listed';
end

-- The last error lines of Ashita's newest log (logs\MM_DD_YYYY HH.MM.SS.txt): where and what, without the time.
local function ashita_errors(root)
    local logs = root .. '\\logs\\';
    local ok, files = pcall(ashita.fs.get_dir, logs, '.*.txt', true);
    if (not ok or type(files) ~= 'table') then return {}; end
    local newest, key;
    for _, f in ipairs(files) do
        local mo, d, y, h, mi, s = f:match('^(%d+)_(%d+)_(%d+) (%d+)%.(%d+)%.(%d+)%.txt$');
        if (mo ~= nil) then
            local k = ('%s%s%s%s%s%s'):format(y, mo, d, h, mi, s);
            if (key == nil or k > key) then newest, key = f, k; end
        end
    end
    if (newest == nil) then return {}; end
    local out = {};
    local fh = io.open(logs .. newest, 'r');
    if (fh == nil) then return {}; end
    for line in fh:lines() do
        local lvl, where, msg = line:match('^[^|]*|%s*(%u+)%s*|%s*(.-)%s*|%s*(.*)$');
        if (lvl == 'ERROR' or lvl == 'CRITICAL') then
            out[#out + 1] = ('%s: %s'):format(where, msg);
            if (#out > ERRORS) then table.remove(out, 1); end
        end
    end
    fh:close();
    return out;
end

-- Each piece asked for apart: one that fails (an API missing under Wine, say) says '?' and the rest still go in.
local function try(f, ...)
    local ok, r = pcall(f, ...);
    return ok and r or '?';
end

-- The report's text, from what o gives and what the PC says (env: the PC's part, given by a test instead).
function M.text(o, env)
    local lines = { ('%s %s'):format(o.name, o.version or '?') };
    for _, k in ipairs({ 'ashita', 'game', 'windows', 'cpu', 'd3d8', 'suite', 'addons' }) do
        lines[#lines + 1] = ('%s: %s'):format(k, env[k] or '?');
    end
    lines[#lines + 1] = '';
    lines[#lines + 1] = ('-- %s'):format(o.name);
    for _, l in ipairs(o.lines or {}) do lines[#lines + 1] = l; end
    lines[#lines + 1] = '';
    lines[#lines + 1] = ('-- %s\'s last warnings'):format(o.name);
    for _, l in ipairs(#(env.notes or {}) > 0 and env.notes or { 'none' }) do lines[#lines + 1] = l; end
    lines[#lines + 1] = '';
    lines[#lines + 1] = '-- the last errors in Ashita\'s log';
    for _, l in ipairs(#(env.errors or {}) > 0 and env.errors or { 'none' }) do lines[#lines + 1] = l; end
    for i, l in ipairs(lines) do lines[i] = M.scrub(l, env.who); end
    return table.concat(lines, '\n') .. '\n';
end

function M.run(o)
    local root = try(function () return AshitaCore:GetInstallPath(); end);
    local env = {
        ashita = try(function () local v = file_version(module_path('Ashita.dll')); return v; end),
        game = try(game), windows = try(windows), cpu = try(cpu), d3d8 = try(d3d8), suite = try(suite), addons = try(addons),
        notes = notes, errors = root ~= '?' and try(ashita_errors, (root:gsub('[\\/]$', ''))) or {},
    };
    if (type(env.errors) ~= 'table') then env.errors = {}; end
    local you = try(function () return AshitaCore:GetMemoryManager():GetParty():GetMemberName(0); end);
    env.who = { you = you ~= '?' and you or nil, user = os.getenv('USERNAME') };
    local text = M.text(o, env);
    local f = io.open((o.dir:gsub('[\\/]+$', '')) .. '\\report.txt', 'w');
    local saved = f ~= nil;
    if (saved) then f:write(text); f:close(); end
    local okg, imgui = pcall(require, 'imgui');
    local copied = okg and imgui.SetClipboardText ~= nil and pcall(imgui.SetClipboardText, text);
    -- (one short line, as every message of the suite: nothing is sent anywhere, and the report holds no paths or names)
    if (not copied and not saved) then return 'Couldn\'t save the report.'; end
    local where = copied and saved and 'copied and saved to report.txt' or copied and 'copied' or 'saved to report.txt';
    return ('Report %s. Paste it into a new issue: github.com/xirefined/%s/issues'):format(where, o.name);
end

return M;
