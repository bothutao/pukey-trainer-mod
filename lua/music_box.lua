-- ============================================================================
-- PGST Music Box  ·  ISOxo "inhuman" CS2 Music Kit
-- Requires PGST Mod v0.31.8+ (ui.load_audio / ui.audio_play(id, startSec) / ui.audio_seek)
--
-- 规则（与游戏状态对应）：
--   1  Main menu     不在拼酒时
--   2  Choose team   不使用
--   3  Match start   开始拼酒第一轮时
--   4/5 Round start  后续新一轮开始（随机）
--   6/7 Action       准备好杯子时（随机）
--   8-10             不使用
--   11 Round won     本轮自己上升度数 <= 对面
--   12 Round lost    本轮自己上升度数 >  对面
--   13 Death camera   自己 >= 自己上限，且对面 < 对面上限
--   14 MVP anthem     对面 >= 对面上限，且自己 < 自己上限
--   15 Match end      自己和对面都 >= 各自上限
--
-- 播放所有权只有一个 nowPlaying 变量：任何切歌都先停旧 id 再放新歌。
-- ============================================================================

local POLL_MS = 100
local RETRY_MS = 3000

local function log(msg)
  pgst.log("MUSIC_BOX " .. tostring(msg))
end

if type(ui.load_audio) ~= "function" or type(ui.audio_seek) ~= "function" then
  log("ERROR: this script needs PGST Mod v0.31.8+; current=" .. tostring(pgst.version()))
  return
end

-- pgst.scripts_dir() 不带末尾反斜杠，自己补上再拼素材路径。
local baseDir = pgst.scripts_dir()
if baseDir:sub(-1) ~= "\\" and baseDir:sub(-1) ~= "/" then baseDir = baseDir .. "\\" end
local MUSIC_DIR = baseDir .. "assets\\music_box\\"

-- ============================== 曲目表 ==============================
-- start : 从音频第几秒开始播放（0 = 从头；循环回卷时从 0 开始）
-- loop  : 是否循环。true = 播完从头再来；false = 只播一遍，播完静音等下个状态
-- 想调整哪一首，直接改对应编号这一行的 start / loop 即可。
local TRACKS = {
  [1]  = { file = "01_main_menu.mp3",        title = "Main menu",       start = 0.0, loop = true }, -- 不在拼酒
  [2]  = { file = "02_choose_team.mp3",      title = "Choose team",     start = 0.0, loop = false }, -- 不使用
  [3]  = { file = "03_match_start.mp3",      title = "Match start",     start = 0.0, loop = false }, -- 第一轮
  [4]  = { file = "04_round_start_1.mp3",    title = "Round start 1",   start = 0.0, loop = false }, -- 后续轮次（随机）
  [5]  = { file = "05_round_start_2.mp3",    title = "Round start 2",   start = 0.0, loop = false }, -- 后续轮次（随机）
  [6]  = { file = "06_action_1.mp3",         title = "Action 1",        start = 0.0, loop = false }, -- 准备好杯子（随机）
  [7]  = { file = "07_action_2.mp3",         title = "Action 2",        start = 0.0, loop = false }, -- 准备好杯子（随机）
  [8]  = { file = "08_bomb_planted.mp3",     title = "Bomb planted",    start = 0.0, loop = false }, -- 不使用
  [9]  = { file = "09_bomb_10_seconds.mp3",  title = "Bomb 10 seconds", start = 0.0, loop = false }, -- 不使用
  [10] = { file = "10_round_10_seconds.mp3", title = "Round 10 seconds",start = 0.0, loop = false }, -- 不使用
  [11] = { file = "11_round_won.mp3",        title = "Round won",       start = 0.0, loop = false }, -- 本轮增量 <= 对面
  [12] = { file = "12_round_lost.mp3",       title = "Round lost",      start = 0.0, loop = false }, -- 本轮增量 > 对面
  [13] = { file = "13_death_camera.mp3",     title = "Death camera",    start = 0.0, loop = false }, -- 自己到上限
  [14] = { file = "14_mvp_anthem.mp3",       title = "MVP anthem",      start = 0.0, loop = false }, -- 对面到上限
  [15] = { file = "15_match_end.mp3",        title = "Match end",       start = 0.0, loop = false }, -- 两边都到上限
}

local CUE_MENU       = 1
local CUE_MATCH      = 3
local CUE_ROUND      = { 4, 5 }
local CUE_ACTION     = { 6, 7 }
local CUE_ROUND_WON  = 11
local CUE_ROUND_LOST = 12
local CUE_DEATH      = 13
local CUE_MVP        = 14
local CUE_MATCH_END  = 15

local function title_of(cue)
  local t = TRACKS[cue]
  return t and t.title or ("?" .. tostring(cue))
end

local function pick(cues)
  return cues[math.random(#cues)]
end

local function is_start_cue(cue)
  return cue == CUE_MATCH or cue == CUE_ROUND[1] or cue == CUE_ROUND[2]
end

-- ============================ 播放状态 ============================
-- 唯一的播放所有者：
--   nowPlaying = { key=cue, id=audio id, title=..., start=秒, loop=bool, ended=bool }
local nowPlaying = nil
local expected = nil
local expectedReason = ""
local audioIds = {}
local failedAt = {}

-- ============================ 对局状态 ============================
local tracked = false
local prevTurn = nil
local baseTurn = nil
local baseYou = nil
local baseFemme = nil
local drinkYou = nil
local drinkFemme = nil
local drinkDirty = false
local cupsPending = false
local lastOutcomeCue = nil

local function read_state()
  local ok, s = pcall(game.state)
  if ok and type(s) == "table" then return s end
  return nil
end

local function read_you()
  local ok, v = pcall(game.you)
  if ok and type(v) == "table" then return v end
  return nil
end

local function read_femme()
  local ok, v = pcall(game.femme)
  if ok and type(v) == "table" then return v end
  return nil
end

local function num(v)
  return type(v) == "number" and v or nil
end

local function stop_current(why)
  if not nowPlaying then return end
  local np = nowPlaying
  nowPlaying = nil  -- 先清空，再停旧 id
  pcall(ui.audio_stop, np.id)
  log(string.format("STOP  %d %-16s id=%s (%s)", np.key, np.title, tostring(np.id), tostring(why or "")))
end

-- 加载一首音频；同一编号只加载一次。失败返回 nil 并写日志。
local function ensure_audio(cue)
  if audioIds[cue] then return audioIds[cue] end
  local t = TRACKS[cue]
  if not t then
    log("bad cue " .. tostring(cue))
    return nil
  end
  local path = MUSIC_DIR .. t.file
  local ok, got = pcall(ui.load_audio, path)
  if not ok then
    log(string.format("LOAD ERROR cue=%d %s: %s", cue, t.title, tostring(got)))
    return nil
  end
  if not got then
    log(string.format("LOAD FAILED cue=%d %s path=%s", cue, t.title, path))
    return nil
  end
  audioIds[cue] = got
  local okd, dur = pcall(ui.audio_duration, got)
  log(string.format("LOAD  %d %-16s id=%s dur=%s", cue, t.title, tostring(got),
    okd and string.format("%.2fs", tonumber(dur) or 0) or "?"))
  return got
end

-- 真正开始一个 cue：设置是否循环 + 用 start 秒作为起始位置。
local function start_track(cue, why)
  local t = TRACKS[cue]
  if not t then return false end
  local id = ensure_audio(cue)
  if not id then
    failedAt[cue] = pgst.now()
    return false
  end
  local loop = t.loop ~= false
  local startSec = tonumber(t.start) or 0.0
  if startSec < 0.0 then startSec = 0.0 end
  pcall(ui.audio_set_loop, id, loop)
  local okp, ret = pcall(ui.audio_play, id, startSec)
  if not okp or not ret then
    failedAt[cue] = pgst.now()
    log(string.format("PLAY FAILED cue=%d id=%s ok=%s ret=%s", cue, tostring(id), tostring(okp), tostring(ret)))
    return false
  end
  failedAt[cue] = nil
  nowPlaying = { key = cue, id = id, title = t.title, start = startSec, loop = loop, ended = false }
  log(string.format("PLAY  %d %-16s id=%s loop=%s start=%.2fs (%s)",
    cue, t.title, tostring(id), loop and "yes" or "no", startSec, tostring(why or expectedReason)))
  return true
end

-- 把 expected 变成实际播放。旧歌一定先停，再加载/播放新歌。
local function apply_expected(why)
  local cue = expected
  if cue == nil then
    stop_current(why)
    return
  end

  local now = pgst.now()
  if failedAt[cue] and (now - failedAt[cue]) < RETRY_MS then return end

  if nowPlaying and nowPlaying.key == cue then
    if nowPlaying.ended then return end  -- loop=false 已经播完一次，静音等下个状态
    local okp, playing = pcall(ui.audio_is_playing, nowPlaying.id)
    if okp and playing then return end
    local okq, paused = pcall(ui.audio_is_paused, nowPlaying.id)
    if okq and paused then return end

    if not nowPlaying.loop then
      nowPlaying.ended = true
      log(string.format("END   %d %-16s loop=false (one-shot finished)", cue, nowPlaying.title))
      return
    end

    -- loop=true 的意外停止（例如窗口最小化时 C++ 会停掉 waveOut）。
    -- 只有游戏在前台时才重播，避免最小化时每 100ms 启一次。
    local okf, fg = false, false
    if input and type(input.is_foreground) == "function" then
      okf, fg = pcall(input.is_foreground)
    end
    if not (okf and fg) then return end
    local okr, ret = pcall(ui.audio_play, nowPlaying.id, nowPlaying.start)
    if okr and ret then
      log(string.format("REPLAY %d %s loop=yes start=%.2fs (%s)",
        nowPlaying.key, nowPlaying.title, nowPlaying.start, tostring(why or "")))
    else
      failedAt[cue] = now
      log(string.format("REPLAY FAILED cue=%d ok=%s ret=%s", cue, tostring(okr), tostring(ret)))
    end
    return
  end

  if nowPlaying then stop_current("switch") end
  start_track(cue, why or expectedReason)
end

-- restart=true：同一 cue 也从头重新触发（新一轮开始用）。
local function set_expected(cue, why, restart)
  expectedReason = why or ""
  if expected == cue then
    if restart and nowPlaying and nowPlaying.key == cue then
      stop_current("restart")
    end
    apply_expected(why)
    return
  end
  expected = cue
  log(string.format("CUE   %d %-16s <= %s", cue, title_of(cue), tostring(why or "")))
  apply_expected(why)
end

local function reset_round_tracking(s, why)
  baseTurn = s and s.turn or nil
  local y = read_you()
  local f = read_femme()
  baseYou = y and tonumber(y.current) or nil
  baseFemme = f and tonumber(f.current) or nil
  drinkYou = nil
  drinkFemme = nil
  drinkDirty = false
  cupsPending = false
  lastOutcomeCue = nil
  if why then
    log(string.format("ROUND turn=%s baseYou=%s baseFemme=%s (%s)", tostring(baseTurn),
      tostring(baseYou), tostring(baseFemme), tostring(why)))
  end
end

local function start_round(s, cue, why)
  reset_round_tracking(s, why)
  set_expected(cue, why, true)
end

-- 本轮双方喝完后，按“本轮增量”或“各自 current >= 各自 max”判定。
local function evaluate_outcome()
  if not tracked then return end
  local y = read_you()
  local f = read_femme()

  local yOver, fOver = false, false
  local yCur, yMax, fCur, fMax = nil, nil, nil, nil
  if y then
    yCur, yMax = num(y.current), num(y.max)
    if yCur and yMax and yMax > 0 then yOver = yCur >= yMax end
  end
  if f then
    fCur, fMax = num(f.current), num(f.max)
    if fCur and fMax and fMax > 0 then fOver = fCur >= fMax end
  end

  -- 只要有一边到上限就立刻判终局；另一边随后也到上限会再升级成 15。
  local cue
  if yOver or fOver then
    if yOver and fOver then
      cue = CUE_MATCH_END
    elseif yOver then
      cue = CUE_DEATH
    else
      cue = CUE_MVP
    end
    if lastOutcomeCue ~= cue then
      lastOutcomeCue = cue
      log(string.format("OUTCOME cue=%d %-12s you=%s/%s femme=%s/%s overYou=%s overFemme=%s",
        cue, title_of(cue), tostring(yCur), tostring(yMax), tostring(fCur), tostring(fMax),
        tostring(yOver), tostring(fOver)))
    end
    set_expected(cue, string.format("over-limit you=%s/%s femme=%s/%s",
      tostring(yCur), tostring(yMax), tostring(fCur), tostring(fMax)))
    return
  end

  if drinkYou == nil or drinkFemme == nil or baseYou == nil or baseFemme == nil then return end
  local dYou = drinkYou - baseYou
  local dFemme = drinkFemme - baseFemme
  if dYou <= dFemme then
    cue = CUE_ROUND_WON
  else
    cue = CUE_ROUND_LOST
  end
  if lastOutcomeCue ~= cue then
    lastOutcomeCue = cue
    log(string.format("OUTCOME cue=%d %-12s dYou=%s dFemme=%s you=%s/%s femme=%s/%s",
      cue, title_of(cue), tostring(dYou), tostring(dFemme),
      tostring(yCur), tostring(yMax), tostring(fCur), tostring(fMax)))
  end
  set_expected(cue, string.format("round outcome dYou=%s dFemme=%s", tostring(dYou), tostring(dFemme)))
end

pgst.on_event("cups_ready", function()
  cupsPending = true
end)

pgst.on_event("drink", function(side, current)
  local s = read_state()
  if not s or not s.in_game or not tracked or baseTurn ~= s.turn then return end
  if side == 0 then
    drinkYou = tonumber(current)
  else
    drinkFemme = tonumber(current)
  end
  drinkDirty = true
end)

local function tick()
  local s = read_state()
  if not s then
    -- 子系统暂未定位：不切歌，等 state 回来。
    if tracked then
      tracked = false
      prevTurn = nil
      baseTurn = nil
      baseYou, baseFemme = nil, nil
      drinkYou, drinkFemme, drinkDirty = nil, nil, false
      cupsPending = false
    end
    apply_expected("watchdog")
    return
  end

  if not s.in_game then
    tracked = false
    prevTurn = s.turn
    baseTurn = nil
    baseYou, baseFemme = nil, nil
    drinkYou, drinkFemme, drinkDirty = nil, nil, false
    cupsPending = false
    set_expected(CUE_MENU, "not in_game")
    apply_expected("watchdog")
    return
  end

  -- 进入拼酒 / 新开拼酒
  if not tracked then
    tracked = true
    prevTurn = s.turn
    local cue = (s.turn == 0) and CUE_MATCH or pick(CUE_ROUND)
    start_round(s, cue, string.format("in_game start turn=%s", tostring(s.turn)))
  elseif prevTurn ~= nil and s.turn ~= prevTurn then
    local from = prevTurn
    prevTurn = s.turn
    local cue, why
    if s.turn == 0 or s.turn < from then
      cue = CUE_MATCH
      why = string.format("first round (turn %s -> %s)", tostring(from), tostring(s.turn))
    else
      cue = pick(CUE_ROUND)
      why = string.format("new round (turn %s -> %s)", tostring(from), tostring(s.turn))
    end
    start_round(s, cue, why)
  else
    -- 脚本在一轮中途装入时，game.you/femme 可能还拿不到；还没喝过这一轮就补抓基线。
    if baseYou == nil or baseFemme == nil then
      local y = read_you()
      local f = read_femme()
      if baseTurn == s.turn then
        if baseYou == nil and drinkYou == nil and y then baseYou = tonumber(y.current) end
        if baseFemme == nil and drinkFemme == nil and f then baseFemme = tonumber(f.current) end
      end
    end
  end

  prevTurn = s.turn

  -- 新一轮开始后第一次 cups_ready：进入 Action 6/7（随机）。
  -- 同一轮后续又 ready 不重切；每一轮由 start_round 清掉 pending。
  if cupsPending then
    cupsPending = false
    if is_start_cue(expected) then
      set_expected(pick(CUE_ACTION), "cups ready")
    end
  end

  -- drink 事件只负责记值；真正切歌只在主线程 tick 里做。
  if drinkDirty then
    drinkDirty = false
    evaluate_outcome()
  end

  apply_expected("watchdog")
end

local seed = (os.time() or 0) % 2147483647
seed = (seed + (pgst.now() % 100000)) % 2147483647
math.randomseed(seed)

pgst.every(POLL_MS, tick)
log(string.format("loaded version=%s poll=%dms dir=%s", tostring(pgst.version()), POLL_MS, MUSIC_DIR))
tick()
