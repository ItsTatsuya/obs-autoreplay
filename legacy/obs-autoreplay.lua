-- obs-autoreplay.lua : ShadowPlay-style Instant Replay for OBS Studio (Lua / obslua)
obs = obslua

local TAG = "[AutoReplay] "
local SCENE_NAME, DESK_NAME, GAME_NAME = "AutoReplay", "AR Desktop", "AR Game"

local DEFAULT_EXCLUDES = "chrome.exe,msedge.exe,firefox.exe,zen.exe,brave.exe,opera.exe,vivaldi.exe,vlc.exe,mpv.exe,explorer.exe,discord.exe,obs64.exe,steamwebhelper.exe,msedgewebview2.exe,spotify.exe,applicationframehost.exe"

---------------------------------------------------------------- logging
local function log(msg) obs.script_log(obs.LOG_INFO, TAG .. tostring(msg)) end
local function warn(msg) obs.script_log(obs.LOG_WARNING, TAG .. tostring(msg)) end
local function safe(name, fn)
  return function(...)
    local ok, err = pcall(fn, ...)
    if not ok then warn("error in " .. name .. ": " .. tostring(err)) end
  end
end

---------------------------------------------------------------- Win32 via ffi
local ffi, C
do
  local ok, f = pcall(require, "ffi")
  if ok then
    ffi = f
    pcall(ffi.cdef, [[
      int GetSystemMetrics(int n);
      int MessageBeep(unsigned int t);
      int MultiByteToWideChar(unsigned int cp, unsigned long fl, const char *s, int n, wchar_t *w, int wn);
      int CreateDirectoryW(const wchar_t *p, void *sa);
      unsigned long GetFileAttributesW(const wchar_t *p);
      int MoveFileExW(const wchar_t *a, const wchar_t *b, unsigned long fl);
      void *CreateFileW(const wchar_t *p, unsigned long acc, unsigned long share, void *sa, unsigned long disp, unsigned long fl, void *tmpl);
      int WriteFile(void *h, const void *buf, unsigned long n, unsigned long *written, void *ov);
      int CloseHandle(void *h);
    ]])
    C = ffi.C
  end
end

local function wide(s)
  local n = C.MultiByteToWideChar(65001, 0, s, #s, nil, 0)
  local buf = ffi.new("wchar_t[?]", n + 1)
  C.MultiByteToWideChar(65001, 0, s, #s, buf, n)
  buf[n] = 0
  return buf
end

local function beep(t) if C then pcall(C.MessageBeep, t) end end

local function path_exists(p)
  if C then return C.GetFileAttributesW(wide(p)) ~= 0xFFFFFFFF end
  local f = io.open(p, "rb"); if f then f:close(); return true end; return false
end

local function norm(p) return (tostring(p or ""):gsub("/", "\\"):gsub("\\+$", "")) end

local function mkdirs(path)
  path = norm(path)
  if path == "" then return false end
  if path_exists(path) then return true end
  if C then
    local acc = ""
    for part in (path .. "\\"):gmatch("([^\\]*)\\") do
      acc = (acc == "") and part or (acc .. "\\" .. part)
      if part ~= "" and not acc:match("^%a:$") and not path_exists(acc) then
        C.CreateDirectoryW(wide(acc), nil)
      end
    end
  else
    os.execute('mkdir "' .. path .. '"')
  end
  return path_exists(path)
end

local function write_file(path, data)
  if not C then
    local f = io.open(path, "wb"); if not f then return false end
    f:write(data); f:close(); return true
  end
  local h = C.CreateFileW(wide(path), 0x40000000, 0, nil, 2, 0x80, nil)
  if h == ffi.cast("void *", -1) then return false end
  local w = ffi.new("unsigned long[1]")
  local ok = C.WriteFile(h, data, #data, w, nil) ~= 0
  C.CloseHandle(h)
  return ok
end

local function move_file(a, b, replace)
  if C then return C.MoveFileExW(wide(a), wide(b), replace and 1 or 0) ~= 0 end
  if replace then os.remove(b) end
  return os.rename(a, b) and true or false
end

---------------------------------------------------------------- state
local cfg = {
  start_trigger = "obs_start", capture_mode = "game_and_desktop",
  stop_on_game_exit = true, stop_grace_sec = 15,
  output_dir = "D:\\Recordings", rename_clips = true, save_sound = true,
  replay_seconds = 300, replay_max_mb = 3000, codec = "h264", cqp = 20, fps = 60,
  excluded = DEFAULT_EXCLUDES,
}
local script_settings = nil
local loading_finished = false
local setup_done = false
local restart_needed = false
local status_text = ""

local game_src = nil          -- ref-held "AR Game" source
local game_sh = nil           -- its signal handler (not ref-counted)
local desk_item = nil         -- scene item (valid while scene alive; no ref taken)
local hooked = { on = false, exe = "", title = "", class = "" }
local last_game = { name = nil, time = 0 }
local grace_pending = false
local hotkey_ids = {}

local function lower(s) return tostring(s or ""):lower() end

local function is_excluded(exe)
  exe = lower(exe)
  if exe == "" then return false end
  for item in lower(cfg.excluded):gmatch("[^,]+") do
    if item:gsub("^%s+", ""):gsub("%s+$", "") == exe then return true end
  end
  return false
end

local function game_active() return hooked.on and not is_excluded(hooked.exe) end

local function effective_trigger()
  if cfg.capture_mode == "game_only" and cfg.start_trigger ~= "manual" then return "game_launch" end
  return cfg.start_trigger
end

local function sanitize(s)
  s = tostring(s or ""):gsub('[\\/:*?"<>|%c]', ""):gsub("^%s+", ""):gsub("%s+$", "")
  if #s > 60 then
    local cut = 60
    while cut > 0 do
      local b = s:byte(cut + 1)
      if b and b >= 0x80 and b < 0xC0 then cut = cut - 1 else break end
    end
    s = s:sub(1, cut):gsub("%s+$", "")
  end
  s = s:gsub("[%. ]+$", "")
  return s
end

local function friendly_name(title, exe)
  local n = sanitize(title)
  if n == "" then n = sanitize((tostring(exe or ""):gsub("%.[eE][xX][eE]$", ""))) end
  if n == "" then n = "Game" end
  return n
end

---------------------------------------------------------------- replay buffer control
local function rb_active() return obs.obs_frontend_replay_buffer_active() end

local function rb_start(why)
  if rb_active() then return end
  if restart_needed then
    log("replay buffer start skipped (" .. why .. "): output settings were just applied, restart OBS first")
    return
  end
  local pc = obs.obs_frontend_get_profile_config()
  if pc and not obs.config_get_bool(pc, "AdvOut", "RecRB") then
    warn("replay buffer start skipped (" .. why .. "): RecRB is disabled in profile; press 'Apply recommended output settings' and restart OBS")
    return
  end
  log("starting replay buffer: " .. why)
  obs.obs_frontend_replay_buffer_start()
end

local function rb_stop(why)
  if not rb_active() then return end
  log("stopping replay buffer: " .. why)
  obs.obs_frontend_replay_buffer_stop()
end

local function grace_cb()
  obs.remove_current_callback()
  grace_pending = false
  local ok, err = pcall(function()
    if not game_active() then rb_stop("game exited, grace period elapsed") end
  end)
  if not ok then warn("error in grace_cb: " .. tostring(err)) end
end

local function cancel_grace(why)
  if grace_pending then
    obs.timer_remove(grace_cb)
    grace_pending = false
    log("pending replay buffer stop cancelled: " .. why)
  end
end

local function schedule_grace()
  if grace_pending then return end
  local sec = tonumber(cfg.stop_grace_sec) or 15
  if sec < 0 then sec = 0 end
  grace_pending = true
  log("replay buffer will stop in " .. sec .. "s unless a game hooks again")
  obs.timer_add(grace_cb, math.max(1, math.floor(sec * 1000)))
end

---------------------------------------------------------------- visibility / trigger
local last_vis = nil
local function apply_visibility(reason)
  if not desk_item then return end
  local vis
  if cfg.capture_mode == "game_only" then vis = false
  elseif cfg.capture_mode == "desktop_only" then vis = true
  else vis = not game_active() end
  obs.obs_sceneitem_set_visible(desk_item, vis)
  if last_vis ~= vis then
    last_vis = vis
    log("desktop capture " .. (vis and "VISIBLE" or "HIDDEN") .. " (" .. tostring(reason) .. ")")
  end
end

local function apply_trigger(reason)
  local t = effective_trigger()
  if t == "obs_start" then
    cancel_grace("trigger is obs_start")
    rb_start("trigger obs_start (" .. reason .. ")")
  elseif t == "game_launch" then
    if game_active() then
      cancel_grace("game active")
      rb_start("game launch (" .. reason .. ")")
    elseif cfg.stop_on_game_exit and rb_active() and reason == "settings changed" then
      schedule_grace()
    end
  else
    cancel_grace("trigger is manual")
  end
end

local function on_game_state_changed(reason)
  apply_visibility(reason)
  if not setup_done then return end
  local t = effective_trigger()
  if game_active() then
    cancel_grace("game hooked")
    if t == "game_launch" then rb_start("game launch: " .. friendly_name(hooked.title, hooked.exe)) end
  else
    if t == "game_launch" and cfg.stop_on_game_exit and rb_active() then schedule_grace() end
  end
end

---------------------------------------------------------------- game capture signals
local function set_hooked(on, exe, title, class)
  local was = game_active()
  if (not on) and hooked.on and not is_excluded(hooked.exe) then
    last_game.name = friendly_name(hooked.title, hooked.exe)
    last_game.time = os.time()
  end
  hooked.on, hooked.exe, hooked.title, hooked.class = on, exe or "", title or "", class or ""
  if on then
    log(string.format("game_capture HOOKED exe=%s title=%q class=%s excluded=%s",
      hooked.exe, hooked.title, hooked.class, tostring(is_excluded(hooked.exe))))
  else
    log("game_capture UNHOOKED")
  end
  if was ~= game_active() or on then on_game_state_changed(on and "hooked" or "unhooked") end
end

local function on_hooked(cd)
  local ok, err = pcall(function()
    local title = obs.calldata_string(cd, "title")
    local class = obs.calldata_string(cd, "class")
    local exe = obs.calldata_string(cd, "executable")
    set_hooked(true, exe, title, class)
  end)
  if not ok then warn("error in on_hooked: " .. tostring(err)) end
end

local function on_unhooked(cd)
  local ok, err = pcall(set_hooked, false, "", "", "")
  if not ok then warn("error in on_unhooked: " .. tostring(err)) end
end

local function query_hooked()
  if not game_src then return end
  local ph = obs.obs_source_get_proc_handler(game_src)
  if not ph then return end
  local cd = obs.calldata_create()
  local ok = obs.proc_handler_call(ph, "get_hooked", cd)
  if ok then
    local h = obs.calldata_bool(cd, "hooked")
    if h then
      set_hooked(true, obs.calldata_string(cd, "executable"), obs.calldata_string(cd, "title"), obs.calldata_string(cd, "class"))
    else
      hooked.on = false
      log("initial state: no game hooked")
    end
  else
    warn("get_hooked proc call failed")
  end
  obs.calldata_destroy(cd)
end

local function disconnect_signals()
  if game_sh then
    obs.signal_handler_disconnect(game_sh, "hooked", on_hooked)
    obs.signal_handler_disconnect(game_sh, "unhooked", on_unhooked)
    game_sh = nil
  end
  hooked.on, hooked.exe, hooked.title, hooked.class = false, "", "", ""
  if game_src then
    obs.obs_source_release(game_src)
    game_src = nil
  end
  desk_item = nil
  last_vis = nil
end

local function teardown(why)
  cancel_grace("teardown")
  disconnect_signals()
  setup_done = false
  log("teardown: " .. tostring(why))
end

---------------------------------------------------------------- scene / sources
local function ensure_source(id, name, settings_fn)
  local src = obs.obs_get_source_by_name(name)
  if src then return src end
  local s = obs.obs_data_create()
  settings_fn(s)
  src = obs.obs_source_create(id, name, s, nil)
  obs.obs_data_release(s)
  if src then log("created source " .. name .. " (" .. id .. ")") else warn("failed to create source " .. name) end
  return src
end

local function ensure_in_scene(scene, src, name)
  local item = obs.obs_scene_find_source(scene, name)
  if not item then
    item = obs.obs_scene_add(scene, src)
    log("added " .. name .. " to scene")
  end
  return item
end

-- Scale an item to fit the canvas (letterboxed, centred) so a game running below
-- monitor resolution still fills the frame instead of sitting in the top-left corner.
local function fit_to_canvas(item)
  if not item then return end
  local ovi = obs.obs_video_info()
  if not obs.obs_get_video_info(ovi) then return end
  local pos = obs.vec2()
  pos.x, pos.y = 0, 0
  obs.obs_sceneitem_set_pos(item, pos)
  obs.obs_sceneitem_set_alignment(item, 5) -- OBS_ALIGN_LEFT | OBS_ALIGN_TOP
  local b = obs.vec2()
  b.x, b.y = ovi.base_width, ovi.base_height
  obs.obs_sceneitem_set_bounds_type(item, obs.OBS_BOUNDS_SCALE_INNER)
  obs.obs_sceneitem_set_bounds_alignment(item, 0) -- centre
  obs.obs_sceneitem_set_bounds(item, b)
end

-- monitor_capture defaults to a dummy "select a display" entry, so pick the primary
-- monitor unless the user already chose a valid one.
local function ensure_monitor(src)
  if not src then return end
  local s = obs.obs_source_get_settings(src)
  local current = obs.obs_data_get_string(s, "monitor_id")
  local props = obs.obs_source_properties(src)
  local p = props and obs.obs_properties_get(props, "monitor_id")
  local primary, first, valid = nil, nil, false
  if p then
    for i = 0, obs.obs_property_list_item_count(p) - 1 do
      local name = obs.obs_property_list_item_name(p, i) or ""
      local val = obs.obs_property_list_item_string(p, i) or ""
      if val ~= "" and val ~= "DUMMY" then
        first = first or val
        if name:find("Primary") then primary = primary or val end
        if val == current then valid = true end
      end
    end
  end
  if props then obs.obs_properties_destroy(props) end
  local pick = primary or first
  if not valid and pick then
    obs.obs_data_set_string(s, "monitor_id", pick)
    obs.obs_source_update(src, s)
    log("desktop capture monitor set to " .. pick)
  end
  obs.obs_data_release(s)
end

local function setup_scene()
  local scene_src = obs.obs_get_source_by_name(SCENE_NAME)
  local scene
  local created = false
  if scene_src then
    scene = obs.obs_scene_from_source(scene_src) -- no ref
  else
    scene = obs.obs_scene_create(SCENE_NAME)      -- owned ref
    created = true
    log("created scene " .. SCENE_NAME)
  end
  if not scene then warn("could not get scene"); if scene_src then obs.obs_source_release(scene_src) end; return false end

  local desk = ensure_source("monitor_capture", DESK_NAME, function(s)
    obs.obs_data_set_bool(s, "capture_cursor", true)
  end)
  local game = ensure_source("game_capture", GAME_NAME, function(s)
    obs.obs_data_set_string(s, "capture_mode", "any_fullscreen")
    obs.obs_data_set_bool(s, "capture_cursor", true)
    obs.obs_data_set_bool(s, "allow_transparency", false)
    obs.obs_data_set_bool(s, "anti_cheat_hook", true)
  end)

  ensure_monitor(desk)

  if desk and game then
    -- add desktop first so game ends up on top
    local di = ensure_in_scene(scene, desk, DESK_NAME)
    local gi = ensure_in_scene(scene, game, GAME_NAME)
    fit_to_canvas(di)
    fit_to_canvas(gi)
    if di then obs.obs_sceneitem_set_order(di, obs.OBS_ORDER_MOVE_BOTTOM) end
    if gi then
      obs.obs_sceneitem_set_order(gi, obs.OBS_ORDER_MOVE_TOP)
      obs.obs_sceneitem_set_visible(gi, true) -- must stay visible so it keeps hooking
    end
    desk_item = di
  end
  if desk then obs.obs_source_release(desk) end

  game_src = game -- keep ref until disconnect_signals()

  local cur = obs.obs_frontend_get_current_scene()
  local ss = obs.obs_scene_get_source(scene)
  if ss and (not cur or cur ~= ss) then
    obs.obs_frontend_set_current_scene(ss)
    log("set current program scene to " .. SCENE_NAME)
  end
  if cur then obs.obs_source_release(cur) end

  if created then obs.obs_scene_release(scene) end
  if scene_src then obs.obs_source_release(scene_src) end
  return game_src ~= nil and desk_item ~= nil
end

---------------------------------------------------------------- encoder / profile config
local function encoder_id()
  if cfg.codec == "hevc" then return "obs_nvenc_hevc_tex" end
  if cfg.codec == "av1" then return "obs_nvenc_av1_tex" end
  return "obs_nvenc_h264_tex"
end

local function profile_dir()
  if obs.obs_frontend_get_current_profile_path then
    local ok, p = pcall(obs.obs_frontend_get_current_profile_path)
    if ok and p and p ~= "" then return norm(p) end
  end
  local name = obs.obs_frontend_get_current_profile()
  local appdata = os.getenv("APPDATA")
  if not name or not appdata then return nil end
  return appdata .. "\\obs-studio\\basic\\profiles\\" .. name
end

local function screen_size()
  local w, h = 1920, 1080
  if C then
    local ok, rw, rh = pcall(function() return C.GetSystemMetrics(0), C.GetSystemMetrics(1) end)
    if ok and rw and rw > 0 and rh and rh > 0 then w, h = rw, rh end
  end
  return w, h
end

local function apply_output_settings()
  local ok, err = pcall(function()
    local pc = obs.obs_frontend_get_profile_config()
    if not pc then warn("no profile config available"); return end
    local w, h = screen_size()
    local dir = norm(cfg.output_dir)
    if not mkdirs(dir) then warn("could not create output dir " .. dir) end

    obs.config_set_string(pc, "Output", "Mode", "Advanced")
    obs.config_set_string(pc, "Output", "FilenameFormatting", "%CCYY-%MM-%DD %hh-%mm-%ss")
    obs.config_set_string(pc, "AdvOut", "RecType", "Standard")
    obs.config_set_string(pc, "AdvOut", "RecEncoder", encoder_id())
    obs.config_set_string(pc, "AdvOut", "RecFilePath", dir)
    obs.config_set_string(pc, "AdvOut", "RecFormat2", "mp4")
    obs.config_set_int(pc, "AdvOut", "RecTracks", 1)
    obs.config_set_bool(pc, "AdvOut", "RecRB", true)
    obs.config_set_int(pc, "AdvOut", "RecRBTime", cfg.replay_seconds)
    obs.config_set_int(pc, "AdvOut", "RecRBSize", cfg.replay_max_mb)
    obs.config_set_bool(pc, "AdvOut", "RecUseRescale", false)
    obs.config_set_bool(pc, "AdvOut", "FFOutputToFile", true)
    obs.config_set_int(pc, "Video", "BaseCX", w)
    obs.config_set_int(pc, "Video", "BaseCY", h)
    obs.config_set_int(pc, "Video", "OutputCX", w)
    obs.config_set_int(pc, "Video", "OutputCY", h)
    obs.config_set_int(pc, "Video", "FPSType", 0)
    obs.config_set_string(pc, "Video", "FPSCommon", tostring(cfg.fps))
    obs.config_set_string(pc, "Video", "ColorFormat", "NV12")
    local r = obs.config_save(pc)
    log("profile config written (" .. w .. "x" .. h .. "@" .. cfg.fps .. ", " .. encoder_id() .. ", RB " .. cfg.replay_seconds .. "s/" .. cfg.replay_max_mb .. "MB), config_save=" .. tostring(r))

    local pdir = profile_dir()
    if pdir then
      local prof = ""
      if cfg.codec == "h264" then prof = '"profile":"high",'
      elseif cfg.codec == "hevc" then prof = '"profile":"main",' end
      local json = string.format('{"rate_control":"CQP","cqp":%d,"preset2":"p5","tune":"hq","multipass":"qres",%s"bf":2,"keyint_sec":2,"lookahead":false}', cfg.cqp, prof)
      local dst = pdir .. "\\recordEncoder.json"
      local tmp = dst .. ".tmp"
      if write_file(tmp, json) and move_file(tmp, dst, true) then
        log("wrote " .. dst)
      else
        warn("failed to write " .. dst)
      end
    else
      warn("profile directory unknown; recordEncoder.json not written")
    end
    restart_needed = true
    status_text = "Output settings applied. Restart OBS to apply."
    log("RESTART OBS to apply the new output settings")
  end)
  if not ok then warn("apply_output_settings failed: " .. tostring(err)) end
end

---------------------------------------------------------------- replay saved -> rename
local function unique_path(dir, base, ext)
  local p = dir .. "\\" .. base .. "." .. ext
  local i = 2
  while path_exists(p) do
    p = dir .. "\\" .. base .. " (" .. i .. ")." .. ext
    i = i + 1
  end
  return p
end

local function on_replay_saved()
  local path = obs.obs_frontend_get_last_replay()
  if not path or path == "" then warn("replay saved but no path reported"); return end
  path = norm(path)
  if cfg.save_sound then beep(0x40) end
  if not cfg.rename_clips then log("replay saved: " .. path); return end

  local name
  if game_active() then
    name = friendly_name(hooked.title, hooked.exe)
  elseif last_game.name and (os.time() - last_game.time) < (tonumber(cfg.replay_seconds) or 300) then
    name = last_game.name
  else
    name = "Desktop"
  end
  local ext = path:match("%.([^%.\\]+)$") or "mp4"
  local fdir = path:match("^(.*)\\[^\\]*$") or ""
  local dir = norm(cfg.output_dir)
  if dir == "" then dir = fdir end
  mkdirs(dir)
  local base = name .. " " .. os.date("%Y.%m.%d - %H.%M.%S")
  local target = unique_path(dir, base, ext)
  if lower(target) == lower(path) then log("replay saved: " .. path); return end
  if move_file(path, target, false) then
    log("replay saved and renamed: " .. target)
  else
    warn("rename failed, clip left at " .. path)
  end
end

---------------------------------------------------------------- setup
local function setup()
  local ok, err = pcall(function()
    teardown("pre-setup")
    if not setup_scene() then warn("scene setup incomplete"); return end
    local sh = obs.obs_source_get_signal_handler(game_src)
    if sh then
      obs.signal_handler_connect(sh, "hooked", on_hooked)
      obs.signal_handler_connect(sh, "unhooked", on_unhooked)
      game_sh = sh
      log("connected to game_capture signals")
    else
      warn("no signal handler on " .. GAME_NAME)
    end
    query_hooked()
    apply_visibility("setup")

    -- first-run auto configuration
    if script_settings and not obs.obs_data_get_bool(script_settings, "autoconfigured_v1") then
      log("first run: applying recommended output settings")
      apply_output_settings()
      obs.obs_data_set_bool(script_settings, "autoconfigured_v1", true)
    end
    setup_done = true
    apply_trigger("setup")
  end)
  if not ok then warn("setup failed: " .. tostring(err)) end
end

local function on_frontend_event(ev)
  local ok, err = pcall(function()
    if ev == obs.OBS_FRONTEND_EVENT_FINISHED_LOADING then
      loading_finished = true
      setup()
    elseif ev == obs.OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGED then
      if loading_finished then setup() end
    elseif ev == obs.OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP or ev == obs.OBS_FRONTEND_EVENT_EXIT then
      teardown(ev == obs.OBS_FRONTEND_EVENT_EXIT and "exit" or "scene collection cleanup")
    elseif ev == obs.OBS_FRONTEND_EVENT_REPLAY_BUFFER_SAVED then
      on_replay_saved()
    elseif ev == obs.OBS_FRONTEND_EVENT_REPLAY_BUFFER_STARTED then
      log("replay buffer started")
    elseif ev == obs.OBS_FRONTEND_EVENT_REPLAY_BUFFER_STOPPED then
      log("replay buffer stopped")
    end
  end)
  if not ok then warn("error in frontend event: " .. tostring(err)) end
end

---------------------------------------------------------------- hotkeys
local HOTKEYS = {
  { id = "autoreplay.save", desc = "AutoReplay: Save replay", key = "hk_save", def = '{"bindings":[{"key":"OBS_KEY_F10","alt":true}]}',
    fn = function()
      if rb_active() then obs.obs_frontend_replay_buffer_save(); log("hotkey: save replay")
      else warn("hotkey: save replay ignored, replay buffer is not active"); beep(0x10) end
    end },
  { id = "autoreplay.toggle_buffer", desc = "AutoReplay: Toggle instant replay", key = "hk_toggle",
    def = '{"bindings":[{"key":"OBS_KEY_F10","alt":true,"shift":true}]}',
    fn = function()
      if rb_active() then rb_stop("hotkey") else restart_needed = false; rb_start("hotkey") end
    end },
  { id = "autoreplay.toggle_record", desc = "AutoReplay: Toggle recording", key = "hk_record", def = '{"bindings":[{"key":"OBS_KEY_F9","alt":true}]}',
    fn = function()
      if obs.obs_frontend_recording_active() then log("hotkey: stop recording"); obs.obs_frontend_recording_stop()
      else log("hotkey: start recording"); obs.obs_frontend_recording_start() end
    end },
}

local function register_hotkeys(settings)
  for _, hk in ipairs(HOTKEYS) do
    local fn = hk.fn
    local hid = obs.obs_hotkey_register_frontend(hk.id, hk.desc, safe(hk.id, function(pressed) if pressed then fn() end end))
    hotkey_ids[hk.key] = hid
    -- A saved (even empty) binding wins, so a user can unbind a key; defaults only on first use.
    local loaded = false
    if obs.obs_data_has_user_value(settings, hk.key) then
      local arr = obs.obs_data_get_array(settings, hk.key)
      if arr then
        obs.obs_hotkey_load(hid, arr)
        obs.obs_data_array_release(arr)
        loaded = true
      end
    end
    if not loaded then
      local d = obs.obs_data_create_from_json(hk.def)
      if d then
        local da = obs.obs_data_get_array(d, "bindings")
        if da then obs.obs_hotkey_load(hid, da); obs.obs_data_array_release(da) end
        obs.obs_data_release(d)
      end
    end
  end
end

---------------------------------------------------------------- script interface
function script_description()
  return "ShadowPlay-style Instant Replay: always-on replay buffer, automatic game/desktop switching, clips named after the game.\n"
      .. "Hotkeys (OBS Settings > Hotkeys): Alt+F10 save replay, Alt+Shift+F10 toggle instant replay, Alt+F9 toggle recording."
end

function script_defaults(s)
  obs.obs_data_set_default_string(s, "start_trigger", "obs_start")
  obs.obs_data_set_default_string(s, "capture_mode", "game_and_desktop")
  obs.obs_data_set_default_bool(s, "stop_on_game_exit", true)
  obs.obs_data_set_default_int(s, "stop_grace_sec", 15)
  obs.obs_data_set_default_string(s, "excluded", DEFAULT_EXCLUDES)
  obs.obs_data_set_default_string(s, "output_dir", "D:\\Recordings")
  obs.obs_data_set_default_bool(s, "rename_clips", true)
  obs.obs_data_set_default_bool(s, "save_sound", true)
  obs.obs_data_set_default_int(s, "replay_seconds", 300)
  obs.obs_data_set_default_int(s, "replay_max_mb", 3000)
  obs.obs_data_set_default_string(s, "codec", "h264")
  obs.obs_data_set_default_int(s, "cqp", 20)
  obs.obs_data_set_default_int(s, "fps", 60)
  obs.obs_data_set_default_bool(s, "autoconfigured_v1", false)
end

local function read_settings(s)
  cfg.start_trigger = obs.obs_data_get_string(s, "start_trigger")
  cfg.capture_mode = obs.obs_data_get_string(s, "capture_mode")
  cfg.stop_on_game_exit = obs.obs_data_get_bool(s, "stop_on_game_exit")
  cfg.stop_grace_sec = obs.obs_data_get_int(s, "stop_grace_sec")
  cfg.excluded = obs.obs_data_get_string(s, "excluded")
  cfg.output_dir = obs.obs_data_get_string(s, "output_dir")
  cfg.rename_clips = obs.obs_data_get_bool(s, "rename_clips")
  cfg.save_sound = obs.obs_data_get_bool(s, "save_sound")
  cfg.replay_seconds = obs.obs_data_get_int(s, "replay_seconds")
  cfg.replay_max_mb = obs.obs_data_get_int(s, "replay_max_mb")
  cfg.codec = obs.obs_data_get_string(s, "codec")
  cfg.cqp = math.max(14, math.min(30, obs.obs_data_get_int(s, "cqp")))
  cfg.fps = obs.obs_data_get_int(s, "fps")
end

function script_update(s)
  script_settings = s
  local ok, err = pcall(function()
    read_settings(s)
    if setup_done then
      log("settings changed: trigger=" .. cfg.start_trigger .. " mode=" .. cfg.capture_mode)
      apply_visibility("settings changed")
      apply_trigger("settings changed")
    end
  end)
  if not ok then warn("script_update error: " .. tostring(err)) end
end

function script_properties()
  local p = obs.obs_properties_create()
  local info = obs.obs_properties_add_text(p, "status_info", "Status", obs.OBS_TEXT_INFO)
  obs.obs_property_set_description(info, status_text ~= "" and status_text or "Ready.")

  local l = obs.obs_properties_add_list(p, "start_trigger", "Start instant replay", obs.OBS_COMBO_TYPE_LIST, obs.OBS_COMBO_FORMAT_STRING)
  obs.obs_property_list_add_string(l, "When OBS starts", "obs_start")
  obs.obs_property_list_add_string(l, "When a game launches", "game_launch")
  obs.obs_property_list_add_string(l, "Manual only", "manual")

  l = obs.obs_properties_add_list(p, "capture_mode", "Capture mode", obs.OBS_COMBO_TYPE_LIST, obs.OBS_COMBO_FORMAT_STRING)
  obs.obs_property_list_add_string(l, "Game and desktop (auto switch)", "game_and_desktop")
  obs.obs_property_list_add_string(l, "Game only (runs only while a game is hooked)", "game_only")
  obs.obs_property_list_add_string(l, "Desktop only", "desktop_only")

  obs.obs_properties_add_bool(p, "stop_on_game_exit", "Stop replay buffer when the game exits")
  obs.obs_properties_add_int(p, "stop_grace_sec", "Stop grace period (seconds)", 0, 3600, 1)
  obs.obs_properties_add_text(p, "excluded", "Excluded executables (comma separated)", obs.OBS_TEXT_DEFAULT)
  obs.obs_properties_add_path(p, "output_dir", "Output folder", obs.OBS_PATH_DIRECTORY, "", nil)
  obs.obs_properties_add_bool(p, "rename_clips", "Rename clips to '<Game> YYYY.MM.DD - HH.MM.SS'")
  obs.obs_properties_add_bool(p, "save_sound", "Play sound when a clip is saved")
  obs.obs_properties_add_int(p, "replay_seconds", "Replay length (seconds)", 5, 3600, 5)
  obs.obs_properties_add_int(p, "replay_max_mb", "Replay max memory (MB)", 100, 32000, 100)

  l = obs.obs_properties_add_list(p, "codec", "Video codec (NVENC)", obs.OBS_COMBO_TYPE_LIST, obs.OBS_COMBO_FORMAT_STRING)
  obs.obs_property_list_add_string(l, "H.264", "h264")
  obs.obs_property_list_add_string(l, "HEVC", "hevc")
  obs.obs_property_list_add_string(l, "AV1", "av1")
  obs.obs_properties_add_int_slider(p, "cqp", "Quality (CQP, lower = better)", 14, 30, 1)
  obs.obs_properties_add_int(p, "fps", "FPS", 1, 240, 1)

  obs.obs_properties_add_button(p, "apply_btn", "Apply recommended output settings (restart OBS afterwards)",
    function(props, prop)
      local ok, err = pcall(function()
        apply_output_settings()
        local st = obs.obs_properties_get(props, "status_info")
        if st then obs.obs_property_set_description(st, status_text) end
      end)
      if not ok then warn("apply button error: " .. tostring(err)) end
      return true
    end)
  return p
end

function script_save(settings)
  for _, hk in ipairs(HOTKEYS) do
    local hid = hotkey_ids[hk.key]
    if hid then
      local arr = obs.obs_hotkey_save(hid)
      if arr then
        obs.obs_data_set_array(settings, hk.key, arr)
        obs.obs_data_array_release(arr)
      end
    end
  end
end

function script_load(settings)
  script_settings = settings
  local ok, err = pcall(function()
    read_settings(settings)
    obs.obs_frontend_add_event_callback(on_frontend_event)
    register_hotkeys(settings)
    local cur = obs.obs_frontend_get_current_scene()
    if cur then
      obs.obs_source_release(cur)
      loading_finished = true
      log("script loaded after OBS finished loading; running setup")
      setup()
    else
      log("script loaded during OBS startup; waiting for FINISHED_LOADING")
    end
  end)
  if not ok then warn("script_load error: " .. tostring(err)) end
end

function script_unload()
  pcall(function()
    obs.obs_frontend_remove_event_callback(on_frontend_event)
    teardown("script unload")
  end)
end
