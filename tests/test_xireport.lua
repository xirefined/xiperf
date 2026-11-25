-- Tests for xireport.lua (the suite's bug report): its text and what it takes out of it. The same file in every addon
-- of the suite; run from tests\ with LuaJIT (the PC's part is given, so it runs anywhere).
package.path = '../addon/?.lua;../addon/ximap/?.lua;../addon/xirange/?.lua;../addon/imguiscale/?.lua;../addon/xikeys/?.lua;' .. package.path
local report = require 'xireport'

local fails = 0
local function check(ok, what)
    if (not ok) then fails = fails + 1; print('FAIL ' .. what); end
end

local who = { you = 'Adventurer', user = 'someone' }
local s = report.scrub
check(s([[files in C:\Users\someone\Games\FFXI\ROM (window pieces)]], who) == 'files in <path> (window pieces)', 'a path')
check(s([[F:/Games/ffxi/ashita/addons/x.lua:12: oops]], who) == '<path> oops', 'a path with / and a line number')
check(s([[\\server\share\ffxi\x.dat missing]], who) == '<path> missing', 'a network path')
check(s([[could not read C:\Users\John Smith\x.dll now]], { user = 'John Smith' }) == 'could not read <path> now', 'a Windows name with a space')
check(s([[in C:\Program Files (x86)\FFXI\a b\c.dat, gone]], {}) == 'in <path>, gone', 'folders with spaces and brackets')
check(s('ratio 3:4/5 and a/b', {}) == 'ratio 3:4/5 and a/b', 'no path: kept')
check(s('target ADVENTURER at 3 yalms; adventurer\'s pet', who) == 'target <you> at 3 yalms; <you>\'s pet', 'your name, any case')
check(s('user someone here', who) == 'user <user> here', 'the Windows user name')
check(s('nothing to hide: 4.3.2.1', who) == 'nothing to hide: 4.3.2.1', 'a plain line is kept')
check(s('a.b (x) [y] someone%', { user = 'a.b' }) == '<user> (x) [y] someone%', 'a name with pattern characters')
check(s('Adventurer', {}) == 'Adventurer', 'no names given: nothing taken')

local env = { ashita = '4.3.2.1', game = 'FFXiMain.dll linked 2026-10-05 01:02 UTC, image 0x2c4000 bytes',
              windows = '10.0 build 19045', cpu = 'Some CPU', d3d8 = 'a replacement: DXVK 2.7; d3d9', suite = 'xihdui-0.14.30.dll', addons = 'xihdui, ximap',
              notes = { '12:00:00 could not read C:\\Users\\someone\\x.dat' }, errors = {}, who = who }
local text = report.text({ name = 'xitest', version = '1.2.3', lines = { 'on', 'target Adventurer' } }, env)
check(text:sub(1, 13) == 'xitest 1.2.3\n', 'the first line: the addon and its version')
for _, k in ipairs({ 'ashita: 4.3.2.1', 'game: FFXiMain.dll linked', 'windows: 10.0', 'cpu: Some CPU', 'd3d8: a replacement: DXVK 2.7',
                     'suite: xihdui-0.14.30.dll', 'addons: xihdui, ximap','-- xitest\non\ntarget <you>', 'could not read <path>',
                     '-- the last errors in Ashita\'s log\nnone' }) do
    check(text:find(k, 1, true) ~= nil, 'the report holds ' .. k:gsub('\n', ' / '))
end
check(not text:lower():find('someone', 1, true) and not text:lower():find('adventurer', 1, true), 'no name anywhere in it')
check(text:sub(-1) == '\n', 'it ends with a line end')
local missing = report.text({ name = 'xitest' }, {})
check(missing:find('xitest ?', 1, true) == 1 and missing:find('ashita: ?', 1, true) ~= nil, 'what is not known says ?')

-- settings(): sorted, plain values and lists, no functions
local st = report.settings({ size = 120, on = true, title = 'Map', colour = { 1, 0.5, 0 }, f = print, zoom = { [230] = 2, [231] = 1 } })
check(table.concat(st, '|') == 'colour = { 1, 0.5, 0 }|on = true|size = 120|title = "Map"|zoom = { 2 entries }', 'settings(): ' .. table.concat(st, '|'))
check(#report.settings(nil) == 0, 'settings(nil): none')

-- note(): the last ten kept, oldest first gone
for i = 1, 12 do report.note('warning ' .. i); end
local n = report.notes()
check(#n == 10 and n[1]:find('warning 3$') ~= nil and n[10]:find('warning 12$') ~= nil, 'note(): the last ten kept')

if (fails > 0) then print(('%d xireport check(s) failed'):format(fails)); os.exit(1); end
print('xireport: all checks pass');
