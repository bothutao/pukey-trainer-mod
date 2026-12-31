# PGST Mod v0.31.8

本版汇总 v0.31.6 之后的改动：原生 MP3 播放、起始秒 / seek、音乐盒 Lua 和重新整理的 API 文档。

## 新功能

- **原生独立音频 API**：`ui.load_audio(path)` 直接加载 MP3 等音频，无需视频轨；Media Foundation 整段解码为 PCM，waveOut 播放。
- **从指定位置播放**：`ui.audio_play(id[, startSeconds])`；`ui.audio_seek(id, seconds)` 在播放/暂停中跳转并保持状态。
- **音频控制**：`ui.audio_stop / set_loop / pause / resume / is_playing / is_paused / duration`。
- **音乐盒 Lua**：`lua/music_box.lua` 按拼酒状态切歌（不在拼酒、第一轮、后续轮次、杯子准备好、本轮胜负、终局等）；曲目表可逐首配置 `start`（起始秒）和 `loop`（是否循环）。当前只有 Main menu 循环。
- **API 文档**：`LUA_API.md` 重写为按功能组织的参考（脚本运行时、事件、游戏数据、ImGui、图片、DrawList、音视频、输入、UE、内存）。

## 下载

本次 Release 二进制附件只有：

- `PGSTLauncher.exe` — v0.31.8 启动器，内置新版 `PukeyTrainerOverlay.dll`
- `PukeyTrainerOverlay.dll` — v0.31.8 overlay

本次 Release **不附加 Lua / MP3**。Lua 脚本和音乐素材在 GitHub 仓库的 `lua/` 目录，GitHub 自动生成的 Source code 压缩包会包含它们。

## 使用

1. 用新版 `PGSTLauncher.exe` 启动并注入（或注入已运行的游戏）。
2. 音乐盒：把仓库 `lua/music_box.lua` 复制到 `C:\Users\Public\PGSTMod\`，把 `lua/assets/music_box/` 复制到 `C:\Users\Public\PGSTMod\assets\music_box\`，在 `config.ini` 的 `[scripts]` 加 `music_box.lua=1`（或在脚本页执行/重新扫描）。详见 `lua/README.md`。
3. 旧 v0.31.6 启动器会把 DLL 覆盖回旧版；必须使用本版启动器。

## 注意

- 游戏版本适配仍基于 **1.0.2.3104**。
- 音乐素材来源、署名和 NIGHTMODE 授权说明见 `lua/MP3_NOTICE.md`；音乐不在项目 MIT 许可证范围内。
- 首次播放某首歌会同步解码整首 MP3（长歌可能短暂卡顿），之后使用缓存。
