-- The files Windower gets (windower/MANIFEST) use only what Windower 4's Lua has: plain Lua 5.1 and its bit library
-- (and nothing of Ashita's).
-- LuaJIT, which runs these tests, takes more: ffi, goto and labels, \x and \z escapes, 64-bit literals (123LL).
-- This reads each file's code (strings and comments left out) for those. Run: luajit lua51_check.lua (from tests\).
-- The same file in every addon of the suite (xihdui's tools/suite.py keeps it so); an addon with no Windower files (no
-- windower/MANIFEST) has nothing to check, and passes.
local fails, files = 0, 0
local manifest = io.open('../windower/MANIFEST', 'rb')
if manifest == nil then io.write('lua51_check.lua: no Windower files (windower/MANIFEST): nothing to check\n'); os.exit(0) end
manifest:close()

-- the code of a Lua file, its strings' and comments' contents blanked (their quotes kept), and its strings
local function code_of(src)
    local out, strs, i = {}, {}, 1
    while i <= #src do
        local c = src:sub(i, i)
        local long = src:match('^%-%-%[(=*)%[', i)
        if long then                                    -- a long comment
            local e = src:find(']' .. long .. ']', i, true); i = (e or #src) + #long + 2
        elseif src:sub(i, i + 1) == '--' then          -- a line comment
            local e = src:find('\n', i, true); i = e or #src + 1
        elseif src:match('^%[=*%[', i) then              -- a long string
            local eq = src:match('^%[(=*)%[', i)
            local e = src:find(']' .. eq .. ']', i, true)
            strs[#strs + 1] = { raw = true, s = src:sub(i, (e or #src) + #eq + 1) }
            out[#out + 1] = '""'; i = (e or #src) + #eq + 2
        elseif c == '"' or c == "'" then                 -- a quoted string: to its closing quote
            local j = i + 1
            while j <= #src and src:sub(j, j) ~= c do if src:sub(j, j) == '\\' then j = j + 1 end j = j + 1 end
            strs[#strs + 1] = { s = src:sub(i + 1, j - 1) }
            out[#out + 1] = c .. c; i = j + 1
        else out[#out + 1] = c; i = i + 1 end
    end
    return table.concat(out), strs
end

local function bad(path, what) fails = fails + 1; io.write(('FAIL  %s: %s\n'):format(path, what)) end
for path in io.lines('../windower/MANIFEST') do
    path = path:gsub('%s+$', '')   -- (a checkout's CRLF)
    if path:match('%.lua$') then
        files = files + 1
        local f = assert(io.open('../' .. path, 'rb')); local src = f:read('*a'); f:close()
        local code, strs = code_of(src)
        if code:find('%f[%w_]goto%f[^%w_]') then bad(path, 'goto (Lua 5.2)') end
        if code:find('::[%a_][%w_]*::') then bad(path, 'a label (Lua 5.2)') end
        if src:find('require%s*%(?%s*[\'"]ffi[\'"]') then bad(path, 'ffi (LuaJIT only)') end
        if code:find('%f[%w_]jit%.') then bad(path, 'jit (LuaJIT only)') end
        if code:find('%d[uU]?[lL][lL]%f[^%w_]') then bad(path, 'a 64-bit literal (LuaJIT only)') end
        for _, s in ipairs(strs) do
            if not s.raw then
                local k = 1
                while true do
                    local e = s.s:find('\\', k, true)
                    if not e then break end
                    local nx = s.s:sub(e + 1, e + 1)
                    if nx == 'x' then bad(path, '\\x in a string (Lua 5.2)') elseif nx == 'z' then bad(path, '\\z in a string (Lua 5.2)') end
                    k = e + 2
                end
            end
        end
        -- (nor anything of Ashita's: its core, its libraries, its common's T{} and :fmt)
        if code:find('AshitaCore') or code:find('%f[%w_]ashita%.') then bad(path, "Ashita's API") end
        if code:find('%f[%w_]T%s*{') then bad(path, "T{} (Ashita's common)") end
        if code:find(':fmt%(') then bad(path, ":fmt (Ashita's common)") end
        if src:find([=[require%s*%(?%s*['"]struct['"]]=]) or src:find([=[require%s*%(?%s*['"]common['"]]=]) then bad(path, "an Ashita library") end
        if not loadstring(src) then bad(path, 'does not compile') end
    end
end
io.write(('lua51_check.lua: %d files%s\n'):format(files, fails == 0 and ', plain Lua 5.1' or (', %d FAILED'):format(fails)))
os.exit(fails == 0 and 0 or 1)
