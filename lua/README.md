# 音乐盒 Lua（Music Box）

`music_box.lua` 用 PGST Mod 的拼酒状态选择音乐：不在拼酒、第一轮、后续轮次、杯子准备好、本轮胜负、终局等。  
需要 **PGST Mod v0.31.8 或更高**（`ui.load_audio` / `ui.audio_play(id, 起始秒)` / `ui.audio_seek` 原生 MP3 播放）。API 见 [`../LUA_API.md`](../LUA_API.md)。

现在只有 **1 Main menu** 循环；其它曲目都只播一遍，播完静音等下一次状态切换。

## 安装

1. 把 `music_box.lua` 复制到 `C:\Users\Public\PGSTMod\`（与 `config.ini` 同目录）。
2. 仓库的 `lua/assets/music_box/` 已包含 15 首 MP3。把该 `assets/music_box/` 目录复制到 `C:\Users\Public\PGSTMod\assets\music_box\`。如果使用自己的音乐包，文件名按下面表格即可。
3. 在 `config.ini` 的 `[scripts]` 加一行，或在游戏「脚本」页勾选/执行：

   ```ini
   [scripts]
   music_box.lua=1
   ```

4. 启动器启动并注入，或在脚本页点「重新扫描脚本」/重载 `music_box.lua`。
5. 日志文件 `PGSTMod\PukeyTrainerOverlay.log`，搜索 `MUSIC_BOX`。

## 曲目表

| # | 文件 | 什么时候播 | start | loop |
|---|---|---|---|---:|---|
| 1 | `01_main_menu.mp3` | 不在拼酒时 | 0 | 是 |
| 2 | `02_choose_team.mp3` | 不使用 | 0 | 否 |
| 3 | `03_match_start.mp3` | 开始拼酒第一轮时 | 0 | 否 |
| 4 | `04_round_start_1.mp3` | 后续新一轮开始（和 5 随机） | 0 | 否 |
| 5 | `05_round_start_2.mp3` | 后续新一轮开始（和 4 随机） | 0 | 否 |
| 6 | `06_action_1.mp3` | 准备好杯子（和 7 随机） | 0 | 否 |
| 7 | `07_action_2.mp3` | 准备好杯子（和 6 随机） | 0 | 否 |
| 8 | `08_bomb_planted.mp3` | 暂不使用 | 0 | 否 |
| 9 | `09_bomb_10_seconds.mp3` | 暂不使用 | 0 | 否 |
| 10 | `10_round_10_seconds.mp3` | 暂不使用 | 0 | 否 |
| 11 | `11_round_won.mp3` | 本轮自己上升度数 ≤ 对面 | 0 | 否 |
| 12 | `12_round_lost.mp3` | 本轮自己上升度数 > 对面 | 0 | 否 |
| 13 | `13_death_camera.mp3` | 自己 ≥ 自己上限，且对面 < 对面上限 | 0 | 否 |
| 14 | `14_mvp_anthem.mp3` | 对面 ≥ 对面上限，且自己 < 自己上限 | 0 | 否 |
| 15 | `15_match_end.mp3` | 自己和对面都 ≥ 各自上限 | 0 | 否 |

（13–15 优先于 11/12；两边都过线播 15，只有自己过线播 13，只有对面过线播 14。）

`music_box.lua` 顶部的 `TRACKS` 表就是这张表。每行可改 `start`（从第几秒开始）和 `loop`（是否循环）：

```lua
[13] = { file = "13_death_camera.mp3", title = "Death camera", start = 7.0, loop = false },
```

- `loop=true`：播完从头自动再来。
- `loop=false`：只播一遍，播完静音，等下一次状态切换或重新触发。
- `start=7.0`：第一次从该音频第 7 秒开始；循环回卷时从 0 开始。
- 同一组多首（4/5、6/7）每次随机选一首。

## 状态判断

- **不在拼酒**：`game.state().in_game == false` → 1
- **第一轮**：进入拼酒且 `turn == 0`，或 `turn` 比上一帧变小（新一场拼酒）→ 3
- **后续轮**：拼酒中 `turn` 增加 → 4/5 随机
- **准备好杯子**：监听 `cups_ready`；只在当前是 3/4/5 时切到 6/7；同一轮重复的 `cups_ready` 不重播
- **本轮结果**：监听 `drink(side, current)`，本轮开始时记下 `game.you().current` / `game.femme().current` 作为基线：
  - 先看上限：`current >= max`（各用各的 `max`）
  - 都不超上限时比较本轮增量：自己增量 ≤ 对面增量 → 11 `Round won`，否则 → 12 `Round lost`
- **单变量**：只有一个 `nowPlaying` 持有当前音频；切歌先 `ui.audio_stop(旧 id)` 再加载/播放新歌
- **一次性 cue**：`nowPlaying.ended` 标记播完；之后不会被 watchdog 自动重播

## 限制

- 11/12 依赖游戏自身的 `drink` hook 收到双方写酒量事件及本轮基线。用修改器直接改酒量、锁酒量、卡牌额外多次喝酒等情况，增量可能不准或检测不到两边都喝；正常流程双方各喝一杯是正常的。
- 首次切到一首歌会同步把整首 MP3 解码成 PCM 缓存（长歌可能卡一下），之后复用缓存。
- 游戏窗口最小化时 DLL 会停掉音频；`loop=true` 的 cue 回到前台后会重播，`loop=false` 的被停后会当作播完。
- 2、8、9、10 的 MP3 可放在素材目录，但当前不会自动播放。
- 音频素材版权归原权利人；来源和 NIGHTMODE 授权说明见 [`MP3_NOTICE.md`](MP3_NOTICE.md)。源码仓库和 GitHub 自动生成的 Source code 包包含这些 MP3；Release 的二进制附件只有 `PGSTLauncher.exe` 和 `PukeyTrainerOverlay.dll`。
