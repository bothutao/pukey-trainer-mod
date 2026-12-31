# PGST Mod — 《酒鬼女神的酒诡》

**《酒鬼女神的酒诡》**（PUKEY GODDESS SHOT TRICK）单机本地增强 Mod  
Lua 5.5.1 · Dear ImGui 1.93.1 · Windows x64 · **v0.31.8**

[下载最新 Release](https://github.com/bothutao/pukey-trainer-mod/releases/latest) ·
[Lua API](LUA_API.md) ·
[第三方声明](THIRD_PARTY_NOTICES.md)

> 仅用于本地单机游戏，不适用于联机。截图、游戏名称、角色和商标归其各自权利人所有。

![主界面 · 酒量](docs/screenshots/main.png)

## 截图

| 酒透视 · 三杯度数 ESP | 手牌 / 技能编辑 |
| --- | --- |
| ![酒透视 · 度数 ESP](docs/screenshots/degree-esp.png) | ![手牌 / 技能](docs/screenshots/hand.png) |
| **成长面板** | **Lua 控件 / 视频** |
| ![成长面板](docs/screenshots/growth.png) | ![Lua 控件与视频](docs/screenshots/lua-widgets.png) |
| **3D 图片变换** | **启动器** |
| ![3D 图片变换](docs/screenshots/3d-transform.png) | ![启动器](docs/screenshots/launcher.png) |
| **杂项 · 配置 / 卸载** | |
| ![配置与卸载](docs/screenshots/misc.png) | |

## 包里有什么

| 路径 | 内容 |
| --- | --- |
| `release/PGSTLauncher.exe` | 单文件启动器。内置 v0.31.8 `PukeyTrainerOverlay.dll`；UAC 管理员权限；启动时检查 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`，缺失或内容不一致才写入；支持 Steam 启动或注入已运行的游戏 |
| `release/PukeyTrainerOverlay.dll` | 独立 overlay DLL，可用于手动注入（Cheat Engine 等）；与启动器内嵌 DLL 相同 |
| `dll/` | overlay、启动器源码与 CMake 构建脚本 |
| `LUA_API.md` | Lua API 参考（v0.31.x） |
| `scripts/` | 示例 / 全功能测试 / 调试脚本与素材；`all_features_test.lua` 是一键测试面板 |
| `lua/` | 音乐盒 Lua、说明、授权声明和 `assets/music_box/` 的 15 首 MP3 |
| `tools/embed_resource.py` | 构建后把 DLL 作为 `RT_RCDATA` 资源 id 101 嵌入启动器 exe |
| `vendor/lua-5.5.1/` | 内嵌 Lua 5.5.1 源码 |
| `imgui-1.93.1/` | Dear ImGui 1.93.1 源码 |
| `licenses/`、`THIRD_PARTY_NOTICES.md` | 第三方许可证与声明 |
| `LICENSE` | 本项目自有代码的 MIT 许可证 |

## 亮点

- **游戏读数**：酒量当前/上限/锁定、酒杯度数、进度、回合状态与事件。
- **ESP 绿框**：真实调用 `ProjectWorldLocationToScreen` 投影三只杯子，窗口缩放/分辨率变化后仍贴合。
- **A8 新杯过滤**：旧一轮 3 只杯子还残留时（内存里同时有 6/7 只），按 `drinkData+0xA8` 递增序列立即识别新的 3 只。
- **Lua 5.5.1**：完整的热重载脚本系统；ImGui 控件（Tab/Table/Menu/Popup/Modal/ListBox/Plot…）、样式、自定义字体 Glyph。
- **图片与动画**：PNG/JPG、GIF、内存纹理、UV、九宫格、**homography 透视四边形**、**世界空间 3D 图片**。
- **音视频**：Media Foundation NV12 解码 MP4/WebM，自写 NV12→BGRA + CPU 2x 降采样；waveOut 音频；播放/暂停/恢复/停止/循环/时间。**v0.31.7 新增 `ui.load_audio` 原生独立音频（MP3 等直接播，不需要视频轨）；v0.31.8 新增 `ui.audio_play(id, 起始秒)` / `ui.audio_seek(id, 秒)` 从指定位置播放**。
- **内存工具**：任意地址读写、AOB 扫描、CE 风格 `first_scan` / `next_scan`（exact、changed、increased、decreased、range… 可多扫）。
- **UE 反射**：`ue.find / props / functions / get / call`，可调用 `ProjectWorldLocationToScreen` 等 UFunction。
- **输入**：绝对/相对鼠标移动、自动左键、锁定位置且可被脚本移动的窗口。
- **启动器**：内置 DLL；UAC 管理员；PGSTMod 目录缓存校验（不重复释放）；Steam 启动 / 仅注入。

## 快速使用

1. 把 `scripts\` 里的文件复制到 `C:\Users\Public\PGSTMod\`：
   - `scripts\all_features_test.lua` → `C:\Users\Public\PGSTMod\all_features_test.lua`
   - `scripts\assets\` → `C:\Users\Public\PGSTMod\assets\`
   - `scripts\lib\` → `C:\Users\Public\PGSTMod\lib\`

   （也可以只复制想用的脚本；脚本目录可在游戏「杂项」页修改。）
2. 双击 `release\PGSTLauncher.exe`。会弹出 UAC 管理员确认（未签名程序可能有 SmartScreen 提示）。
   启动器会先检查/更新 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`。
3. 游戏没开：点 **启动并注入**（优先 `steam://rungameid/4150720`，失败时回退直接启动 EXE）。  
   游戏已经开：点 **仅注入已运行游戏**。  
   **没有 Steam** 时：手动双击游戏 EXE，再点「仅注入已运行游戏」，或用「浏览...」选中游戏 EXE。
4. 进入游戏后按 `Insert` 显示/隐藏主菜单。

脚本是否随游戏启动自动加载，由 `C:\Users\Public\PGSTMod\config.ini` 的 `[scripts]` 段控制：

```ini
[scripts]
all_features_test.lua=1
```

`all_features_test.lua` 是非破坏性的全功能面板：游戏状态读数、A8 过滤后的三只酒杯、ImGui 控件/表格/图表、GIF/内存纹理/UV/九宫格/自定义字体、3D 透视图片、音视频、内存扫描、UE 反射、绝对鼠标与锁定位置点击测试。

## 音乐盒 Lua

`lua/music_box.lua` 是 v0.31.8 原生音频 API 的状态音乐盒脚本：按拼酒状态切换音乐，只有 Main menu 循环。  
用法、目录和曲目对应表见 [`lua/README.md`](lua/README.md)；音乐来源与授权说明见 [`lua/MP3_NOTICE.md`](lua/MP3_NOTICE.md)。

## 已知限制

- 依赖当前游戏版本 **1.0.2.3104** 的偏移/对象名/UFunction 布局；游戏更新后可能需要重新适配。
- A8 过滤依赖当前 `drinkData+0xA8` 递增的规律。
- 数值内存扫描首扫是同步的，可写页全扫约数秒；没有 unknown initial value / 指针扫描。
- 启动器未签名，Windows 可能给出 SmartScreen 提示；需要管理员权限才能注入。
- 仅用于本地单机；请遵守游戏服务条款，不要用于联机或分发游戏素材。

## 从源码构建

需要 Visual Studio 2022（C++ 桌面工具集）和 CMake 3.20+。在仓库根目录：

```powershell
cmake -S dll -B dll/build -G "Visual Studio 17 2022" -A x64
cmake --build dll/build --config Release --target PukeyTrainerOverlay
cmake --build dll/build --config Release --target PGSTLauncher

# 把刚编译的 DLL 嵌入启动器（必须做，否则 PGSTLauncher 没有内置 DLL 资源）
python tools/embed_resource.py dll/build/Release/PGSTLauncher.exe dll/build/Release/PukeyTrainerOverlay.dll release/PGSTLauncher.exe
```

`release/PukeyTrainerOverlay.dll` 也可从 `dll/build/Release/` 复制。构建产物目录 `dll/build*/` 已写入 `.gitignore`，不要提交。

## 赞助

**完全自愿，所有功能不靠赞助解锁。** 如果这个 Mod 帮你省了时间，欢迎赞助支持后续维护；不打赏也完全不影响使用。

赞助只是对作者的额外支持，不购买额外授权，也不改变本项目代码的 MIT 许可证。MIT 仍然允许你自由使用、修改、分发和商用，只要保留版权声明和许可证文本。

![赞助码](docs/screenshots/sponsor.png)

感谢每一位使用者的反馈与支持。

## 许可范围 / License

- **本项目原创代码与脚本**：MIT License，见 [LICENSE](LICENSE)。
- **第三方组件**：Lua 5.5.1（MIT）、Dear ImGui 1.93.1（MIT）、inspect.lua（MIT）、dkjson（MIT）；版权和许可证全文见 [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) 与 `licenses/`。
- **音乐盒素材**：ISOxo / NIGHTMODE “INHUMAN” CS2 Music Kit 的 MP3 位于 `lua/assets/music_box/`，不适用本项目 MIT 许可证；来源、署名和授权说明见 [lua/MP3_NOTICE.md](lua/MP3_NOTICE.md)。
- **游戏相关内容**：游戏名称、角色、截图和游戏内其它素材的权利归原开发商/发行商所有，仅用于展示本 Mod；不在本项目 MIT 许可范围内。若权利人要求，会移除相关内容。
- **Windows 系统 DLL**：不随仓库分发。
