# PGST Mod v0.31.6 — 首个公开版本

**《酒鬼女神的酒诡》** 单机本地增强 Mod：Lua 5.5.1 + Dear ImGui 1.93.1 + 原生内存/UE 工具。

![主界面 · 酒量](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/main.png)

| 酒透视 · 三杯度数 ESP | 3D 图片变换 |
| --- | --- |
| ![酒透视 · 度数 ESP](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/degree-esp.png) | ![3D 图片变换](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/3d-transform.png) |
| **手牌 / 技能** | **Lua 控件 / 视频** |
| ![手牌 / 技能](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/hand.png) | ![Lua 控件 / 视频](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/lua-widgets.png) |

## 下载

- **PGSTLauncher.exe** — 单文件启动器，已内置 v0.31.6 Overlay DLL（推荐，普通玩家下这个）
- **PukeyTrainerOverlay.dll** — 独立 DLL，可用 Cheat Engine 等手动注入

## 快速开始

1. 把仓库 `scripts/` 里的文件复制到 `C:\Users\Public\PGSTMod\`（保留 `assets/`、`lib/`）
2. 双击 `PGSTLauncher.exe`，同意 UAC 管理员请求
3. 游戏没开点「启动并注入」；已开点「仅注入已运行游戏」
   - 启动器启动时会检查/更新 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`，不会重复释放
   - **没有 Steam**：手动启动游戏 EXE 后再点「仅注入已运行游戏」
4. 进入游戏按 `Insert` 显示/隐藏主菜单
5. 想自动加载测试面板，在 `C:\Users\Public\PGSTMod\config.ini` 的 `[scripts]` 下加 `all_features_test.lua=1`

## 本次内容

### 游戏读数 / ESP
- 酒量当前/上限/锁定、酒杯度数、成长、回合状态与事件
- ESP 三杯绿框使用真实 `ProjectWorldLocationToScreen` 投影，窗口缩放/分辨率变化后自动跟随
- **A8 新杯过滤**：新一局旧的 3 只杯子还残留（内存里同时 6/7 只）时，按 `drinkData+0xA8` 递增序列立即识别新 3 只，不用等系统清杯

### Lua / UI
- Lua 5.5.1 热重载脚本；ImGui 控件：Tab、Table、Menu、Popup、Modal、ListBox、Plot 等
- 自定义字体 Glyph、GIF 动画、内存纹理、UV 裁剪、九宫格
- **homography 透视四边形** 和 **世界空间 3D 图片**（`ui.draw_image_quad` / `ui.draw_image_3d` / `ui.project_world`）
- 完整 `LUA_API.md`

### 音视频
- Media Foundation 解码 MP4/WebM；NV12 直出 + 自写 NV12→BGRA + CPU 2x 降采样
- `video_play / pause / resume / stop / set_loop / time / duration / size`
- waveOut 音频；脚本停止/重载、游戏最小化会停止播放

### 内存 / UE / 输入
- 任意地址读写、AOB 扫描、CE 风格 `mem.first_scan` / `next_scan`（exact / changed / increased / decreased / range…可反复多扫）
- `ue.find / props / functions / get / call`，可调用 UFunction（如 `ProjectWorldLocationToScreen`）
- 绝对/相对鼠标、自动左键、锁定位置但可被脚本移动的窗口
- `ui.client_to_screen` 做客户区坐标↔系统屏幕坐标换算

### 启动器
- 单文件 `PGSTLauncher.exe` 内嵌 v0.31.6 DLL
- UAC 管理员权限、Steam 启动、仅注入已运行游戏
- 每次启动检查 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`：存在且一致就跳过释放，缺失/不一致才写入

## 注意

- 适配游戏版本 **1.0.2.3104**；其他版本需要重新适配
- 仅用于本地单机；游戏截图/名称/角色归其原权利人所有
- 许可证：本项目原创代码为 MIT（见仓库 `LICENSE`）；Lua、Dear ImGui、inspect.lua、dkjson 的许可证见 `THIRD_PARTY_NOTICES.md` 与 `licenses/`
- 赞助完全自愿，不影响 MIT 许可，所有功能不靠赞助解锁：  
  ![赞助码](https://raw.githubusercontent.com/bothutao/pukey-trainer-mod/main/docs/screenshots/sponsor.png)

感谢使用！如果遇到问题，请带上 Windows 版本、游戏版本和 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.log` 的相关日志发 Issue。
