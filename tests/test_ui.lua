-- xiperf_ui with a stand-in imgui (luajit tests/test_ui.lua, from the project folder): every tab draws, a ticked
-- switch calls its action, a fix this build does not take is greyed with its reason, the profile tab shows its summary.
package.path = './addon/?.lua;' .. package.path
local ui = require 'xiperf_ui';
local fails, checks = 0, 0;
local function check(ok, what) checks = checks + 1; if (not ok) then fails = fails + 1; print('FAIL ' .. what); end end

local seen, click, disabled_depth, greyed = {}, {}, 0, {};
local im = {};
setmetatable(im, { __index = function () return function () return false; end; end });
function im.Begin() return true; end
function im.BeginTabBar() return true; end
function im.BeginTabItem() return true; end
-- imgui's Text functions take a printf format: a bare % (not %%) would crash the game, so it fails here
local bare = 0;
local function fmt(t) if (t:gsub('%%%%', ''):find('%%')) then bare = bare + 1; end return (t:gsub('%%%%', '%%')); end
function im.Text(t) seen[#seen + 1] = fmt(t); end
function im.TextWrapped(t) seen[#seen + 1] = fmt(t); end
function im.TextDisabled(t) seen[#seen + 1] = fmt(t); end
function im.TextColored(_, t) seen[#seen + 1] = fmt(t); end
function im.TextUnformatted(t) seen[#seen + 1] = t; end
function im.BeginDisabled() disabled_depth = disabled_depth + 1; end
function im.EndDisabled() disabled_depth = disabled_depth - 1; end
function im.Checkbox(label, c)
    if (disabled_depth > 0) then greyed[label] = true; end
    if (click[label]) then c[1] = not c[1]; click[label] = nil; return true; end
    return false;
end
function im.Button(label) return click[label] == true; end
function im.SliderInt() return false; end
local font, winsize = 13, nil;
function im.GetFontSize() return font; end
function im.SetNextWindowSize(sz) winsize = sz; end

local called = {};
local st = { compression = false, reuse = true, encoder = true, glare = true, buffers = true, sampler = true, sample_ms = 50 };
local act = setmetatable({}, { __index = function (_, k) return function (on, ms) called[#called + 1] = { k, on, ms }; return k .. ' done'; end; end });
local prof = { running = false, left = function () return 0; end };
local at = { running = false, names = function () return { 'alpha', 'beta' }; end, estimate = function (s) return 2 * (s + 5); end,
             out = { 'gamma  -1.20 ms a frame (-15.0%)' }, path = 'addons.txt', status = function () return nil; end };
local env = { st = st, known = { glare = false }, act = act, prof = prof, at = at, version = 'test',
              live = function () return { fps = 118, worst = 12.3, lights = 20, reused = 400, made = 30, vb_fast = 450, vb_asked = 450, as_used = 1900, as_total = 4096 }; end };

ui.open[1] = true;
click['Texture compression##xiperf_compression'] = true;
ui.render(im, env);
local joined = table.concat(seen, '\n');
check(called[1] and called[1][1] == 'compression' and called[1][2] == true, 'ticking compression calls its action with on');
check(ui.last == 'compression done', 'the action\'s line is the last change');
check(greyed['Light glare##xiperf_glare'] and joined:find('Its code isn\'t in this game version', 1, true), 'a fix whose code was not found is greyed, with its reason');
check(not greyed['Model buffers##xiperf_buffers'], 'the others are not greyed');
check(joined:find('1 fix did not take. A report helps', 1, true), 'a fix that did not take is counted, with the report suggested');
click['Copy report##xiperf_report'] = true;
ui.render(im, env);
click['Copy report##xiperf_report'] = nil;
check(called[#called][1] == 'report', 'the Copy report button makes the report');
click['High##xiperf_prio_high'] = true;
ui.render(im, env);
click['High##xiperf_prio_high'] = nil;
check(called[#called][1] == 'priority' and called[#called][2] == 'high', 'the High button sets the game\'s priority high');
click['Exact##xiperf_x87_exact'] = true;
ui.render(im, env);
click['Exact##xiperf_x87_exact'] = nil;
check(called[#called][1] == 'x87' and called[#called][2] == 'exact', 'the Exact button asks for the exact x87 conversion');
check(joined:find('118 fps', 1, true) and joined:find('400 reused, 30 made anew', 1, true) and joined:find('1900 of 4096 MB', 1, true), 'the live tab shows the readout');
click['Profile 30 s##xiperf_prof'] = true;
seen = {};
ui.render(im, env);
check(called[#called][1] == 'profile' and called[#called][2] == 30, 'the profile button starts a 30 s profile');
prof.summary = { 'frames: 3500, 118 fps; median 8.4 ms, 95% 9.3, 99% 11.2', 'slow frames (over 12.6 ms): 12', '  31.4%  FFXiMain.dll' }; prof.path = 'x.txt';
seen = {};
ui.render(im, env);
joined = table.concat(seen, '\n');
check(joined:find('slow frames (over 12.6 ms): 12', 1, true) and joined:find('In full: x.txt', 1, true), 'the profile tab shows the summary');
check(joined:find('-1.20 ms a frame (-15.0%)', 1, true) and joined:find('alpha, beta', 1, true), 'the addons tab lists them and the last test');
check(joined:find('95% 9.3', 1, true) and joined:find('31.4%  FFXiMain.dll', 1, true), 'lines with % in them show as they are');
check(bare == 0, 'no text reaches imgui with a bare % (it would crash the game): ' .. bare);
font = 26; ui.render(im, env); font = 13;
check(winsize ~= nil and winsize[1] == 840 and winsize[2] == 940, 'sizes follow the font (imguiscale): ' .. tostring(winsize and winsize[1]));
ui.open[1] = false; seen = {};
ui.render(im, env);
check(#seen == 0, 'closed: nothing drawn');
print(('test_ui.lua: %d checks, %d failed'):format(checks, fails));
os.exit(fails == 0 and 0 or 1);
