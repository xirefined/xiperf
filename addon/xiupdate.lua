--[[
* xiupdate - tells you once per game start when a newer release of this addon is on GitHub. The same file ships with
* every addon of the suite (xihdui, xiperf, xiwide, ximap, xirange, imguiscale, xikeys); each addon has its own Lua state, so the copies
* never meet.
*
* It asks GitHub's API for the newest release (pre-releases too) at most once a day, a step per frame (never waiting on the network), and
* says so in the chat once you are in game. Setting up the secure connection takes about 0.2 s (OpenSSL reading the
* certificates, and the DNS lookup), so the check starts only where that cannot be seen: before you are in game (at
* the game's start), or behind the next zone's loading screen (after a reload in game). It only reads a version number: nothing
* is downloaded or installed. GitHub's certificate is checked against Windows' own trusted roots (copied to roots.pem
* for the check). The answer is kept in config\addons\<addon>\update.txt with the on/off switch.
*
*   local update = require 'xiupdate';
*   update.start('xirefined/xihdui');      -- in the load event
*   update.step();                        -- in d3d_present
*   update.command(args, say)             -- for '/<addon> update [on|off|now]'; true when it was handled
--]]

local ffi = require('ffi');

local M = {};

local DAY     = 24 * 60 * 60;
local GIVE_UP = 20;              -- seconds a check may take before it is dropped
local HOST    = 'api.github.com';

local st = { on = true, last = 0, latest = nil };
local repo, dir, job, told, zoning;
local ahead;                     -- st.latest is newer than this addon: worked out when st.latest changes, not every frame

pcall(ffi.cdef, [[
    typedef struct { uint32_t type; const uint8_t* data; uint32_t size; void* info; void* store; } XIUPD_CERT;
    void* CertOpenSystemStoreA(void* prov, const char* name);
    const XIUPD_CERT* CertEnumCertificatesInStore(void* store, const XIUPD_CERT* prev);
    int CertCloseStore(void* store, uint32_t flags);
    int CryptBinaryToStringA(const uint8_t* data, uint32_t size, uint32_t flags, char* out, uint32_t* len);
]]);

-- 'v0.14.27' or '0.14.27' -> { 0, 14, 27 }
local function parts(v)
    local t = {};
    for n in tostring(v):gmatch('%d+') do t[#t + 1] = tonumber(n); end
    return t;
end

local function newer(a, b)
    local x, y = parts(a), parts(b);
    for i = 1, math.max(#x, #y) do
        local p, q = x[i] or 0, y[i] or 0;
        if (p ~= q) then return p > q; end
    end
    return false;
end

local function set_latest(v)
    st.latest = v;
    ahead = (v ~= nil) and newer(v, addon.version);
end

local function read_cfg()
    local f = io.open(dir .. '/update.txt', 'r');
    if (f == nil) then return; end
    for line in f:lines() do
        local k, v = line:match('^(%w+)=(.*)$');
        if (k == 'on') then st.on = (v ~= '0');
        elseif (k == 'last') then st.last = tonumber(v) or 0;
        elseif (k == 'latest' and v ~= '') then set_latest(v); end
    end
    f:close();
end

local function write_cfg()
    ashita.fs.create_directory(dir);
    local f = io.open(dir .. '/update.txt', 'w');
    if (f == nil) then return; end
    f:write(('on=%d\nlast=%d\nlatest=%s\n'):fmt(st.on and 1 or 0, st.last, st.latest or ''));
    f:close();
end

-- Windows' trusted root certificates as PEM, for OpenSSL (which cannot read the Windows store itself).
local function write_roots()
    local crypt = ffi.load('crypt32');
    local store = crypt.CertOpenSystemStoreA(nil, 'ROOT');
    if (store == nil) then return nil; end
    local pem, cert = {}, nil;
    local len = ffi.new('uint32_t[1]');
    while true do
        cert = crypt.CertEnumCertificatesInStore(store, cert);
        if (cert == nil) then break; end
        len[0] = 0;
        if (crypt.CryptBinaryToStringA(cert.data, cert.size, 0, nil, len) ~= 0) then
            local buf = ffi.new('char[?]', len[0]);
            if (crypt.CryptBinaryToStringA(cert.data, cert.size, 0, buf, len) ~= 0) then
                pem[#pem + 1] = ffi.string(buf, len[0]);
            end
        end
    end
    crypt.CertCloseStore(store, 0);
    if (#pem == 0) then return nil; end
    ashita.fs.create_directory(dir);
    local path = dir .. '/roots.pem';
    local f = io.open(path, 'wb');
    if (f == nil) then return nil; end
    f:write(table.concat(pem));
    f:close();
    return path;
end

-- The newest release's tag in GitHub's answer to /releases: the highest version among them, '' when there is none.
-- (Not /releases/latest: that one leaves out pre-releases, and the suite's releases are published as pre-releases.)
function M.newest(body)
    local best = '';
    for tag in tostring(body):gmatch('"tag_name"%s*:%s*"([^"]+)"') do
        if (best == '' or newer(tag, best)) then best = tag; end
    end
    return best;
end

local function in_game()
    local party = AshitaCore:GetMemoryManager():GetParty();
    return party:GetMemberIsActive(0) == 1 and party:GetMemberServerId(0) ~= 0;
end

local function pending(err)
    return err == 'wantread' or err == 'wantwrite' or err == 'timeout';
end

-- The check, one step per call: connect, TLS handshake (GitHub's certificate verified), send, read until GitHub
-- closes the connection.
local function begin()
    local roots = write_roots();
    if (roots == nil) then error('Windows\' certificates could not be read', 0); end
    local socket = require('socket');
    local ssl    = require('socket.ssl');
    local ip = socket.dns.toip(HOST);
    if (ip == nil) then error(HOST .. ' could not be found (no connection?)', 0); end
    local tcp = socket.tcp();
    tcp:settimeout(0);
    tcp:connect(ip, 443);
    return { socket = socket, ssl = ssl, tcp = tcp, roots = roots, stage = 'connect', t0 = os.clock(), got = {} };
end

local function advance(j)
    if (j.stage == 'connect') then
        local _, w = j.socket.select(nil, { j.tcp }, 0);
        if (#w == 0) then return; end
        j.conn = assert(j.ssl.wrap(j.tcp, {
            mode = 'client', protocol = 'any', options = 'all',
            verify = 'peer', cafile = j.roots,
        }));
        j.conn:sni(HOST);
        j.conn:settimeout(0);
        j.stage = 'handshake';
    end
    if (j.stage == 'handshake') then
        local ok, err = j.conn:dohandshake();
        if (not ok) then
            if (pending(err)) then return; end
            error(err);
        end
        -- The certificate chain is verified by the handshake; the name is checked here (LuaSec does not).
        local cert = j.conn:getpeercertificate();
        local names = {};
        for _, ext in pairs(cert and cert:extensions() or {}) do
            for _, n in ipairs((ext.dNSName) or {}) do names[#names + 1] = n; end
        end
        local match = false;
        for _, n in ipairs(names) do
            local pat = '^' .. n:gsub('%.', '%%.'):gsub('^%*', '[^.]+') .. '$';
            if (HOST:match(pat)) then match = true; end
        end
        if (not match) then error('certificate is not for ' .. HOST); end
        j.out = ('GET /repos/%s/releases?per_page=10 HTTP/1.0\r\nHost: %s\r\nUser-Agent: %s/%s\r\n' ..
                 'Accept: application/vnd.github+json\r\nConnection: close\r\n\r\n'):fmt(repo, HOST, addon.name, addon.version);
        j.sent = 0;
        j.stage = 'send';
    end
    if (j.stage == 'send') then
        local n, err, part = j.conn:send(j.out, j.sent + 1);
        n = n or part;
        if (n ~= nil and n > j.sent) then j.sent = n; end
        if (j.sent < #j.out) then
            if (err == nil or pending(err)) then return; end
            error(err);
        end
        j.stage = 'read';
    end
    if (j.stage == 'read') then
        while true do
            local data, err, part = j.conn:receive(8192);
            local chunk = data or part;
            if (chunk ~= nil and #chunk > 0) then j.got[#j.got + 1] = chunk; end
            if (data == nil) then
                if (err == 'closed') then break; end
                if (pending(err)) then return; end
                error(err);
            end
        end
        local body = table.concat(j.got);
        local status = tonumber(body:match('^HTTP/%d%.%d (%d+)'));
        j.stage = 'done';
        if (status == 200) then
            j.tag = M.newest(body);   -- ('' when none is published yet: nothing to say)
        elseif (status == 404) then
            j.tag = '';           -- no release published yet: nothing to say
        else
            error(status and ('HTTP ' .. status) or 'no answer', 0);
        end
    end
end

local function close(j)
    pcall(function () if (j.conn) then j.conn:close(); elseif (j.tcp) then j.tcp:close(); end end);
end

-- a zone's loading screen (the server's zone-in packet): the check may start
ashita.events.register('packet_in', 'xiupdate_packet_cb', function (e)
    if (e.id == 0x000A) then zoning = true; end
end);

function M.start(name)
    repo = name;
    dir = ('%s/config/addons/%s'):fmt(AshitaCore:GetInstallPath(), addon.name);
    read_cfg();
    if (st.on and os.time() - st.last >= DAY) then job = 'wait'; end
end

function M.step()
    if (repo == nil) then return; end
    if (not st.on) then                          -- (switched off during a check: its socket closed now, not left to the GC)
        if (type(job) == 'table') then close(job); end
        job = nil;
        return;
    end
    if (type(job) == 'table') then
        local ok, err = pcall(advance, job);
        if (not ok or job.stage == 'done' or os.clock() - job.t0 > GIVE_UP) then
            if (ok and job.stage == 'done' and job.tag ~= nil) then
                set_latest((job.tag ~= '') and job.tag or nil);
                st.last = os.time();
                write_cfg();
            end
            M.error = (not ok and tostring(err)) or (job.stage ~= 'done' and 'timed out') or nil;
            close(job);
            job = nil;
        end
        return;
    end
    if (job == 'wait' and (zoning or not in_game())) then
        zoning = false;                          -- (a later check waits for the next loading screen, not this one's)
        local ok, j = pcall(begin);
        job = (ok and j) or nil;
        if (not ok) then M.error = tostring(j); end
        return;
    end
    -- (the cheap tests first: once told, or with nothing newer, this is all a frame costs)
    if (told or not ahead or not in_game()) then return; end
    told = true;
    local chat = require('chat');
    print(chat.header(addon.name):append(chat.message(('%s is out (you have %s): '):fmt(st.latest, addon.version)))
        :append(chat.color1(6, ('github.com/%s/releases'):fmt(repo))));
end

-- '/<addon> update' shows the state, 'on' / 'off' switch the check, 'now' checks again at once.
function M.command(args, say)
    if (args[1] ~= 'update') then return false; end
    local a = args[2];
    if (a == 'on' or a == 'off') then
        st.on = (a == 'on');
        write_cfg();
        if (st.on and job == nil and os.time() - st.last >= DAY) then job = 'wait'; end
    elseif (a == 'now') then   -- (asked for: started at once, even in game)
        st.on, st.last, told, zoning = true, 0, false, true;
        job = 'wait';
    end
    local latest = st.latest and (ahead and (st.latest .. ', newer') or st.latest) or 'none published';
    say(('Update check %s; latest release: %s (you have %s).%s'):fmt(st.on and 'on' or 'off', latest, addon.version,
        M.error and (' Last check failed: ' .. M.error) or ''));
    return true;
end

return M;
