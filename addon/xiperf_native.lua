--[[
* xiperf - the DLL as xiperf_core.lua calls it, on Ashita: its exports through LuaJIT's ffi, made into the functions
* the Windower build's DLL gives its Lua itself (src/windower/lua_module.c), with the same names and results: a fix's
* switch takes on (true or false); a *_stats(n) returns n numbers indexed from 0 (an ffi buffer, made once each);
* strings come back as strings. The device the fixes are given is Ashita's (AshitaCore:GetDirect3DDevice()), the
* draw distances read with Ashita's memory search, as before; the DLL's own device finder is used only to say in
* the report whether it finds the same device (it is how the Windower build finds it).
--]]

local ffi = require 'ffi';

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
    void xiperf_glare_device(void* dev);
    void xiperf_glare_stats(double* out);
    int xiperf_profile(const char* path, int ms, void* dev);
    int xiperf_profile_busy(void);
    void xiperf_profile_unhook(void);
    int xiperf_texpool(void* dev, int on);
    void xiperf_texpool_stats(double* out);
    int xiperf_sbguard(void* dev, int on);
    void xiperf_sbguard_stats(double* out);
    int xiperf_sbguard_unseen(char* out, int n);
    int xiperf_priority(int level);
    int xiperf_priority_now(void);
    int xiperf_priority_held(void);
    int xiperf_priority_hook(char* out, int n);
    int xiperf_vb(void* base, int on);
    void xiperf_vb_stats(double* out);
    int xiperf_sse(void* base, int on);
    void xiperf_sse_stats(double* out);
    int xiperf_pads(void* base, int on);
    void xiperf_pads_stats(double* out);
    int xiperf_skin(void* base, int on);
    int xiperf_shadows(void* base, int on);
    void xiperf_shadows_stats(double* out);
    int xiperf_loginwait(void* base, int on);
    void xiperf_loginwait_stats(double* out);
    void xiperf_skin_stats(double* out);
    int xiperf_events(int on);
    int xiperf_vanacore(void);
    void xiperf_events_stats(double* out);
    int xiperf_x87(void* dev, void* base, int mode);
    int xiperf_x87_addon(const char* name);
    void xiperf_x87_stats(double* out);
    int xiperf_mac(void);
    int xiperf_wine(void);
    int xiperf_net(int on);
    int xiperf_env(char* out, int n);
    void xiperf_net_stats(double* out);
    double xiperf_thread_ms(void);
    int xiperf_unload_later(void* dev);
    int xiperf_unload_settle(void);
    void* xiperf_device(void);
    double xiperf_now(void);
    int GetModuleHandleExA(uint32_t flags, const void* addr, void** out);
    uint32_t GetModuleFileNameA(void* m, char* out, uint32_t n);
]]

local M = {};

-- the DLL at path made into the functions; nil and why when it cannot be loaded
function M.load(path)
    local ok, lib = pcall(ffi.load, path);
    if (not ok) then return nil, lib; end
    local N = {};
    local function device() return ffi.cast('void*', AshitaCore:GetDirect3DDevice()); end
    local function b(on) return on and 1 or 0; end
    function N.install() return lib.xiperf_install(nil); end
    function N.uninstall() return lib.xiperf_uninstall(); end
    function N.uncompressed(on) return lib.xiperf_uncompressed(nil, b(on)); end
    -- (the glare fix judges by Ashita's device: the game's is a layer of Ashita's in front of it, in Ashita.dll)
    function N.glare(on) lib.xiperf_glare_device(device()); return lib.xiperf_glare(nil, b(on)); end
    function N.vb(on) return lib.xiperf_vb(nil, b(on)); end
    function N.sse(on) return lib.xiperf_sse(nil, b(on)); end
    function N.pads(on) return lib.xiperf_pads(nil, b(on)); end
    function N.events(on) return lib.xiperf_events(b(on)); end
    function N.vanacore() return lib.xiperf_vanacore(); end
    function N.skin(on) return lib.xiperf_skin(nil, b(on)); end
    function N.shadows(on) return lib.xiperf_shadows(nil, b(on)); end
    function N.loginwait(on) return lib.xiperf_loginwait(nil, b(on)); end
    function N.x87(mode) return lib.xiperf_x87(mode > 0 and device() or nil, nil, mode); end
    function N.x87_addon(name) return lib.xiperf_x87_addon(name); end
    function N.mac() return lib.xiperf_mac(); end
    function N.wine() return lib.xiperf_wine(); end
    function N.net(on) return lib.xiperf_net(b(on)); end
    function N.texpool(on) return lib.xiperf_texpool(on and device() or nil, b(on)); end
    function N.sbguard(on) return lib.xiperf_sbguard(on and device() or nil, b(on)); end
    function N.priority(level) return lib.xiperf_priority(level); end
    function N.priority_now() return lib.xiperf_priority_now(); end
    function N.priority_held() return lib.xiperf_priority_held(); end
    function N.priority_hook() local s = ffi.new('char[96]'); lib.xiperf_priority_hook(s, 96); return ffi.string(s); end
    function N.long_frames() return lib.xiperf_long_frames(); end
    function N.profile_busy() return lib.xiperf_profile_busy(); end
    -- (each stats' buffer made once: read at once by the caller, as the ffi buffers always were)
    local bufs = {};
    for _, name in ipairs({ 'stats', 'glare_stats', 'texpool_stats', 'sbguard_stats', 'vb_stats', 'sse_stats', 'net_stats', 'pads_stats', 'events_stats', 'skin_stats', 'shadows_stats', 'loginwait_stats', 'x87_stats' }) do
        local export = 'xiperf_' .. name;
        N[name] = function (n)
            local buf = bufs[name];
            if (buf == nil) then buf = ffi.new('double[16]'); bufs[name] = buf; end
            lib[export](buf);
            return buf;
        end
    end
    function N.sbguard_unseen() local s = ffi.new('char[160]'); lib.xiperf_sbguard_unseen(s, 160); return ffi.string(s); end
    function N.env() local s = ffi.new('char[1024]'); lib.xiperf_env(s, 1024); return ffi.string(s); end
    function N.frame() lib.xiperf_frame(); end
    function N.unload_later() return lib.xiperf_unload_later(device()); end
    function N.unload_settle() return lib.xiperf_unload_settle(); end
    function N.sampler_start(p, ms) return lib.xiperf_sampler_start(p, ms); end
    function N.sampler_stop() lib.xiperf_sampler_stop(); end
    function N.profile(p, ms) return lib.xiperf_profile(p, ms, device()); end
    function N.profile_unhook() lib.xiperf_profile_unhook(); end
    function N.thread_ms() return lib.xiperf_thread_ms(); end
    function N.now() return lib.xiperf_now(); end
    -- the game's world / entity draw-distance multipliers, with Ashita's memory search (as before)
    function N.draw_distance()
        local p = ashita.memory.find('FFXiMain.dll', 0, '8BC1487408D80D', 0, 0);
        if (p == 0) then return nil, nil; end
        return ashita.memory.read_float(ashita.memory.read_uint32(p + 0x07)), ashita.memory.read_float(ashita.memory.read_uint32(p + 0x0F));
    end
    -- the file name of the module most of a device's 97 methods are in (no folder; as the DLL judges the glare fix by:
    -- not where the table is, which Windows' own Direct3D 8 makes in heap memory); '?' when it can't be read
    local function module_of(dev)
        local ok, name = pcall(function ()
            local vt = ffi.cast('const void***', dev)[0];
            local m, p = ffi.new('void*[1]'), ffi.new('char[260]');
            local count, best, most, none = {}, nil, 0, 0;
            for i = 0, 96 do
                if (ffi.C.GetModuleHandleExA(6, vt[i], m) == 0) then none = none + 1;   -- (6: from an address, refcount unchanged)
                else
                    local k = tonumber(ffi.cast('uintptr_t', m[0]));
                    count[k] = (count[k] or 0) + 1;
                    if (count[k] > most) then most, best = count[k], m[0]; end
                end
            end
            if (none >= most) then return 'no module (made at run time)'; end
            ffi.C.GetModuleFileNameA(best, p, 260);
            return ffi.string(p):match('[^\\/]+$');
        end);
        return ok and name or '?';
    end
    -- the report's line: the DLL's own device finder (the Windower build's way) against Ashita's device
    function N.device_note()
        local mine, ashitas = lib.xiperf_device(), device();
        if (mine == nil) then return ('device: not found in the game\'s code (the Windower build would not find it either); Ashita\'s in %s'):format(module_of(ashitas)); end
        -- (Ashita's and the game's can be two objects, one wrapping the other: the game is handed Ashita's layer)
        return ('device: found in the game\'s code (%s Ashita\'s); the game\'s in %s, Ashita\'s in %s'):format(tonumber(ffi.cast('uintptr_t', mine)) == tonumber(ffi.cast('uintptr_t', ashitas)) and 'the same object as' or 'a layer apart from',
            module_of(mine), module_of(ashitas));
    end
    return N;
end

return M;
