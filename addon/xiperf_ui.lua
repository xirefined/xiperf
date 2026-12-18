--[[
* xiperf_ui - the settings window (/xiperf opens it), in tabs: Settings (each fix on or off, the stall log), Live
* (frame rate and what the fixes are doing now), Profile (a 30 s profile, its summary shown here), Addons (the addon
* test). Changes apply at once, through the same actions as the commands, and the remembered ones are saved the same
* way. Laid out and worded as xihdui's window is (/xh), so the two read alike: titled sections, a line on what each
* tab covers, a short tooltip on every setting (a sentence a line), and a greyed setting with a one-line reason. Sizes
* follow the font (imguiscale makes it larger). Drawn with Ashita's imgui binding; `imgui` is passed in.
--]]

local ui = {};

local HEAD = { 0.95, 0.80, 0.45, 1.0 }           -- (sections' titles: the game's gold, as xihdui's)
local state = {};
local function cell(key, init)
    local c = state[key];
    if (c == nil) then c = { init }; state[key] = c; end
    return c;
end

ui.open = { false };

-- n pixels at imgui's own 13 px font, scaled with the font in use (imguiscale)
local function px(imgui, n)
    local fs = imgui.GetFontSize and imgui.GetFontSize();
    return math.floor(n * (type(fs) == 'number' and fs or 13) / 13 + 0.5);
end

-- a hovered item's tooltip: each sentence on a line of its own, wrapped at about 24 characters' widths (as xihdui's)
local function tip(imgui, t)
    if (t == nil or not imgui.IsItemHovered()) then return; end
    local fs = imgui.GetFontSize and imgui.GetFontSize();
    imgui.BeginTooltip();
    imgui.PushTextWrapPos((type(fs) == 'number' and fs or 13) * 24);
    imgui.TextUnformatted((t:gsub('([%.%?!]) +([%u%d"])', '%1\n%2')));
    imgui.PopTextWrapPos();
    imgui.EndTooltip();
end
-- imgui's Text functions take their string as a printf format: a bare % in it (a profile's "95% 9.81") reads
-- arguments that are not there and the C runtime ends the game (2.11 did, as a profile finished). Every text drawn
-- goes through these, its % doubled.
local function esc(t) return (tostring(t):gsub('%%', '%%%%')); end
local function text(imgui, t) imgui.Text(esc(t)); end
local function wrapped(imgui, t) imgui.TextWrapped(esc(t)); end
local function colored(imgui, c, t) imgui.TextColored(c, esc(t)); end
local function head(imgui, name) imgui.Spacing(); colored(imgui, HEAD, name); imgui.Separator(); imgui.Spacing(); end
local function note(imgui, t) imgui.PushTextWrapPos(0); imgui.TextDisabled(esc(t)); imgui.PopTextWrapPos(); end

local NOT_THIS_BUILD = 'Its code isn\'t in this game version: an update changed it.';   -- (the words /xp status uses)
local OFF_HERE = 'Off here: the game draws through a renderer\'s own Direct3D 8, where it would only slow the game.';

-- a switch: key in env.st (on or off), env.known[key] false greys it with the reason (env.aside[key]: it stays out on
-- purpose, where it would only cost)
local function switch(imgui, env, key, label, t)
    local c = cell(key, false);
    c[1] = env.st[key] == true;
    local off = env.known[key] == false;
    if (off and imgui.BeginDisabled ~= nil) then imgui.BeginDisabled(true); end
    if (imgui.Checkbox(label .. '##xiperf_' .. key, c)) then ui.last = env.act[key](c[1]); end
    if (off and imgui.EndDisabled ~= nil) then imgui.EndDisabled(); end
    tip(imgui, t);
    if (off) then imgui.Indent(px(imgui, 16)); note(imgui, (env.aside or {})[key] and OFF_HERE or NOT_THIS_BUILD); imgui.Unindent(px(imgui, 16)); end
end

local function draw_settings(imgui, env)
    note(imgui, 'Each fix on or off. Compression, texture reuse and the state-block guard are remembered.');
    head(imgui, 'Textures');
    switch(imgui, env, 'compression', 'Texture compression',
        'Off: sharper textures and shorter loading freezes, 4x the memory. On: fewer small hitches. For textures made from now on.');
    switch(imgui, env, 'reuse', 'Reuse textures',
        'Textures the game lets go of are kept and handed back, instead of made anew. Fewer hitches walking.');
    switch(imgui, env, 'encoder', 'Faster texture encoder',
        'xiperf\'s encoder for compressed textures, 3-4x faster than the game\'s.');
    head(imgui, 'CPU priority');
    for i, lv in ipairs({ { 'normal', 'Normal' }, { 'above', 'Above normal' }, { 'high', 'High' } }) do
        if (i > 1) then imgui.SameLine(); end
        local mark = (env.st.priority == lv[1]) and '> ' or '';
        if (imgui.Button(mark .. lv[2] .. '##xiperf_prio_' .. lv[1])) then ui.last = env.act.priority(lv[1]); end
    end
    tip(imgui, 'The game\'s share of the CPU when other programs are busy (remembered). Above normal: before other programs. High: before much of Windows too, for playing.');
    head(imgui, 'x87 code (for Macs)');
    for i, lv in ipairs({ { 'auto', 'Auto' }, { 'off', 'Off' }, { 'exact', 'Exact' }, { 'fast', 'Fast' } }) do
        if (i > 1) then imgui.SameLine(); end
        local mark = (env.st.x87 == lv[1]) and '> ' or '';
        if (imgui.Button(mark .. lv[2] .. '##xiperf_x87_' .. lv[1])) then ui.last = env.act.x87(lv[1]); end
    end
    tip(imgui, 'The game\'s x87 maths run as SSE2, which a Mac runs many times faster (remembered). Auto: exact on a Mac, off everywhere else. Exact: the game\'s own results; slower on a PC. Fast: values held as floats.');
    head(imgui, 'Crash guard');
    switch(imgui, env, 'blocks', 'State-block guard',
        'Textures and buffers the game\'s state blocks saved kept until the block is deleted. With DXVK, a block applied after the game let go of what it saved could crash the game.');
    head(imgui, 'No waiting on the GPU');
    switch(imgui, env, 'glare', 'Light glare',
        'The game\'s check of what is hidden behind something (lamps\' glare, characters, doors) from a few frames before, not waited for. Towns full of lamps.');
    switch(imgui, env, 'buffers', 'Model buffers',
        'Models built without waiting for the GPU to finish drawing the last ones.');
    head(imgui, 'Characters');
    switch(imgui, env, 'sse', 'SSE skinning',
        'Characters moved by their bones with the game\'s own SSE code. Its CPU check only picks it on Intel CPUs.');
    switch(imgui, env, 'skin', 'Skinned vertices',
        'Characters\' moved vertices made in ordinary memory, then copied into the game\'s buffers in one pass. Written straight into them, a few bytes at a time, it was several times slower.');
    switch(imgui, env, 'shadows', 'Character shadows',
        'The round shadow under each character made only from the ground it falls on. The game makes it from all the ground 6 yalms around, though only a yalm or so of it shows.');
    head(imgui, 'No waiting on Windows');
    switch(imgui, env, 'pads', 'Gamepad search',
        'The gamepad looked for only when a device comes or goes. With the one set in the game settings missing, the game looks for it every 1.5 s: measured on Windower, a hitch of 0.1 to 0.4 s each time; on Ashita, under 17 ms a frame.');
    switch(imgui, env, 'net', 'Network numbers',
        'The Network window\'s numbers from a copy refreshed twice a second. Asking Windows each time can take milliseconds.');
    head(imgui, 'Logging in');
    switch(imgui, env, 'login', 'Login wait',
        'After you pick a character, the game fades to black, checks whether the fade is done only every 60 frames, then holds the black screen 60 frames more. On, it logs in as soon as the fade is done: about 2 s sooner at 60 fps.');
    head(imgui, 'Ashita');
    switch(imgui, env, 'events', 'Addon draw events',
        'Ashita\'s addons asked about each draw only while one of them has a handler for it. Ashita looks every draw up in every addon: with 17 addons, about 2 ms a frame.');
    head(imgui, 'Stall log');
    local c = cell('sampler', false);
    c[1] = env.st.sampler == true;
    if (imgui.Checkbox('Log long frames##xiperf_sampler', c)) then ui.last = env.act.sampler(c[1], env.st.sample_ms); end
    tip(imgui, 'Frames longer than the time below go to stalls.log, with what the game was doing.');
    local ms = cell('sample_ms', 50);
    ms[1] = env.st.sample_ms or 50;
    if (not env.st.sampler and imgui.BeginDisabled ~= nil) then imgui.BeginDisabled(true); end
    imgui.PushItemWidth(px(imgui, 210));
    local moved = imgui.SliderInt('Longer than##xiperf_sample_ms', ms, 20, 200, '%d ms');
    imgui.PopItemWidth();
    if (not env.st.sampler and imgui.EndDisabled ~= nil) then imgui.EndDisabled(); end
    tip(imgui, 'Sent when you let go of the slider.');
    if (moved) then env.st.sample_ms = ms[1]; ui.ms_dirty = true; end
    if (ui.ms_dirty and not (imgui.IsAnyItemActive ~= nil and imgui.IsAnyItemActive())) then
        ui.ms_dirty = false;
        if (env.st.sampler) then ui.last = env.act.sampler(true, env.st.sample_ms); end
    end
    if (not env.st.sampler) then imgui.Indent(px(imgui, 16)); note(imgui, 'The stall log is off.'); imgui.Unindent(px(imgui, 16)); end
    head(imgui, 'Last change');
    note(imgui, ui.last or 'Nothing changed yet.');
    head(imgui, 'Problems');
    local missing = 0;
    for k, v in pairs(env.known) do if (v == false and not (env.aside or {})[k]) then missing = missing + 1; end end
    if (missing > 0) then
        colored(imgui, { 1.0, 0.5, 0.4, 1.0 }, ('%d %s not take. A report helps get %s working again.'):format(missing,
            missing == 1 and 'fix did' or 'fixes did', missing == 1 and 'it' or 'them'));
    end
    if (imgui.Button('Copy report##xiperf_report', { 0, 0 })) then ui.last = env.act.report(); end
    tip(imgui, 'Versions, which Direct3D 8 the game uses and each fix\'s state, for a GitHub issue. No paths or names.');
end

local function draw_live(imgui, env)
    note(imgui, 'What the game and the fixes are doing now.');
    local l = env.live();
    head(imgui, 'Frames');
    text(imgui, ('%.0f fps; the worst frame in the last 5 s %.1f ms'):format(l.fps, l.worst));
    tip(imgui, 'Measured at each frame the game shows.');
    head(imgui, 'Fixes');
    text(imgui, ('Lights read without waiting: %d this frame'):format(l.lights));
    text(imgui, ('Textures: %d reused, %d made anew'):format(l.reused, l.made));
    tip(imgui, 'Since texture reuse was turned on.');
    text(imgui, ('Model buffer locks without waiting: %d of %d'):format(l.vb_fast, l.vb_asked));
    tip(imgui, 'Since xiperf was loaded.');
    head(imgui, 'Memory');
    text(imgui, ('Address space: %.0f of %.0f MB'):format(l.as_used, l.as_total));
    tip(imgui, 'FFXI is 32-bit: about 4 GB in all. Compression off uses more.');
    if (l.as_total > 0 and l.as_used / l.as_total > 0.85) then
        colored(imgui, { 1.0, 0.5, 0.4, 1.0 }, 'Nearly full: texture compression on would help.');
    end
end

local function draw_profile(imgui, env)
    note(imgui, 'Where the game\'s time goes. Play normally while it runs.');
    local p = env.prof;
    head(imgui, 'Profile');
    if (p.running) then
        if (imgui.BeginDisabled ~= nil) then imgui.BeginDisabled(true); end
        imgui.Button(('Running: %d s left##xiperf_prof'):format(math.max(0, math.ceil(p.left()))), { 0, 0 });
        if (imgui.EndDisabled ~= nil) then imgui.EndDisabled(); end
    elseif (imgui.Button('Profile 30 s##xiperf_prof', { 0, 0 })) then
        ui.last = env.act.profile(30);
    end
    tip(imgui, 'Records 30 s of play. The summary shows here when done.');
    head(imgui, 'Benchmark');
    local b = env.bench;
    if (b ~= nil and b.running) then
        text(imgui, ('Fixes %s now; %d s left'):format(b.on and 'on' or 'off', math.ceil(b.left())));
        if (imgui.Button('Stop##xiperf_bench_stop', { 0, 0 })) then ui.last = b.stop(); end
    elseif (imgui.Button('Benchmark 60 s##xiperf_bench', { 0, 0 })) then
        ui.last = env.act.bench(60);
    end
    tip(imgui, 'The fixes on, then off, every 5 s, in the same scene. Stand somewhere busy. Compares frame rate, 1% low and hitches.');
    if (b ~= nil and b.out ~= nil) then
        for _, line in ipairs(b.out) do wrapped(imgui, line); end
        note(imgui, 'Saved to ' .. (b.path or ''));
    end
    if (p.summary ~= nil) then
        head(imgui, 'Last profile');
        for _, line in ipairs(p.summary) do wrapped(imgui, line); end
        imgui.Spacing();
        note(imgui, 'In full: ' .. (p.path or ''));
    end
end

local function draw_addons(imgui, env)
    note(imgui, 'What each addon costs the game\'s thread, each unloaded in turn and loaded back. Stand still somewhere busy.');
    local at = env.at;
    head(imgui, 'Test');
    local names = at.names();
    local secs = cell('addon_secs', 5);
    if (at.running) then
        text(imgui, 'Now: ' .. (at.status() or ''));
        if (imgui.Button('Stop##xiperf_addons_stop', { 0, 0 })) then ui.last = at.stop(); end
        tip(imgui, 'The addon out now is loaded back.');
    else
        imgui.PushItemWidth(px(imgui, 210));
        imgui.SliderInt('Each##xiperf_addon_secs', secs, 3, 30, '%d s');
        imgui.PopItemWidth();
        tip(imgui, 'Each measure with and without an addon, three pairs an addon. Longer: steadier numbers.');
        if (#names == 0 and imgui.BeginDisabled ~= nil) then imgui.BeginDisabled(true); end
        if (imgui.Button(('Test %d addons (about %d min)##xiperf_addons'):format(#names, math.ceil(at.estimate(secs[1]) / 60)), { 0, 0 })) then
            ui.last = env.act.addons(secs[1]);
        end
        if (#names == 0 and imgui.EndDisabled ~= nil) then imgui.EndDisabled(); end
        tip(imgui, 'Each addon measured with it and right away without it, three times. xiperf itself stays.');
    end
    local from = at.source or 'the startup script';
    note(imgui, #names > 0 and ((from == 'loaded now' and 'Loaded now' or ('From ' .. from)) .. ': ' .. table.concat(names, ', '))
        or ('No addons loaded, and no /addon load lines in ' .. from .. '.'));
    if (at.out ~= nil) then
        head(imgui, 'Last test');
        for _, l in ipairs(at.out) do wrapped(imgui, l); end
        imgui.Spacing();
        note(imgui, 'Negative: the game is cheaper without it. Saved to ' .. (at.path or ''));
    end
end

ui.TABS = {
    { name = 'Settings', draw = draw_settings },
    { name = 'Live', draw = draw_live },
    { name = 'Profile', draw = draw_profile },
    { name = 'Addons', draw = draw_addons },
};

-- env: { st = the switches' states, known = false where a fix did not find its code, act = the actions (each
-- returns a line saying what changed), live = function returning the readout, prof = the profile's state, version }
function ui.render(imgui, env)
    if (not ui.open[1]) then return; end
    imgui.SetNextWindowSize({ px(imgui, 420), px(imgui, 470) }, ImGuiCond_FirstUseEver or 4);
    if (imgui.Begin(('xiperf %s###xiperf_settings'):format(env.version or ''), ui.open, ImGuiWindowFlags_NoCollapse or 0)) then
        if (imgui.BeginTabBar('##xiperf_tabs', 0)) then
            for _, tb in ipairs(ui.TABS) do
                if (imgui.BeginTabItem(tb.name .. '##xiperf_tab_' .. tb.name, nil)) then
                    tb.draw(imgui, env);
                    imgui.EndTabItem();
                end
            end
            imgui.EndTabBar();
        end
    end
    imgui.End();
end

return ui;
