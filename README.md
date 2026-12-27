# PGST Mod

一个面向单机游戏 **《酒鬼女神的酒诡》**（PUKEY GODDESS SHOT TRICK，Steam AppID 4150720）
的本地内存 / ImGui / Lua 增强工具集合。不是独立游戏，也不是联机外挂；仅在本机单机游戏进程内使用。

**当前版本：v0.31.6**

## 包里有什么

| 路径 | 内容 |
| --- | --- |
| `release/PGSTLauncher.exe` | 单文件启动器。内置 v0.31.6 `PukeyTrainerOverlay.dll`；启动时请求管理员权限，检查 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`，只有缺失或内容不一致时才写入，之后通过 Steam 启动游戏或注入已运行的游戏 |
| `release/PukeyTrainerOverlay.dll` | 独立 overlay DLL，可用于手动注入（Cheat Engine 等）；内容与启动器内嵌 DLL 相同 |
| `dll/` | overlay 源码、启动器源码和 CMake 构建脚本 |
| `LUA_API.md` | Lua API 参考（v0.31.x） |
| `scripts/` | 示例 / 全功能测试 / 调试脚本与素材；`all_features_test.lua` 是覆盖主要功能的一键测试面板 |
| `tools/embed_resource.py` | 构建后把 DLL 作为 `RT_RCDATA` 资源 id 101 嵌入启动器 exe |
| `vendor/lua-5.5.1/` | 内嵌 Lua 5.5.1 源码 |
| `imgui-1.93.1/` | Dear ImGui 1.93.1 源码 |
| `licenses/`、`THIRD_PARTY_NOTICES.md` | 第三方许可证与声明 |
| `LICENSE` | 本项目自有代码的 MIT 许可证 |

## 快速使用

1. 把 `scripts\` 里的文件放到 `C:\Users\Public\PGSTMod\`：
   - `scripts\all_features_test.lua` → `C:\Users\Public\PGSTMod\all_features_test.lua`
   - `scripts\assets\` → `C:\Users\Public\PGSTMod\assets\`
   - `scripts\lib\` → `C:\Users\Public\PGSTMod\lib\`

   （也可以只复制你想用的脚本；脚本目录可在游戏的「杂项」页修改。）
2. 双击 `release\PGSTLauncher.exe`。会弹出 UAC 管理员确认（未签名程序可能有 SmartScreen 提示）。
   启动器会先检查/更新 `C:\Users\Public\PGSTMod\PukeyTrainerOverlay.dll`。
3. 游戏没开：点 **启动并注入**（优先 `steam://rungameid/4150720`，失败时回退直接启动 EXE）。
   游戏已经开：点 **仅注入已运行游戏**。
4. 进入游戏后按 `Insert` 显示/隐藏主菜单。

脚本是否随游戏启动全自动加载由 `C:\Users\Public\PGSTMod\config.ini` 的 `[scripts]` 段控制：

```ini
[scripts]
all_features_test.lua=1
```

`all_features_test.lua` 是一个非破坏性的全功能面板，包含：游戏状态读数、A8 过滤后的三只酒杯、
ImGui 控件/表格/图表、GIF/内存纹理/UV/九宫格/自定义字体、3D 透视图片、音视频、内存扫描、
UE 反射、绝对鼠标与锁定位置点击测试。

## 主要功能

- **游戏读数**：酒量当前/上限/锁定、酒杯度数、进度、回合状态与事件、ESP 绿框（真实
  `ProjectWorldLocationToScreen` 投影）、**A8 序列过滤**（旧轮 3 只残留时仍能立即识别新 3 只）。
- **Lua 5.5.1 脚本**：ImGui 控件（Tab/Table/Menu/Popup/Modal/ListBox/Plot…）、样式、
  自定义字体 Glyph、图片、GIF、内存纹理、UV、九宫格、**homography 透视四边形**和
  **世界空间 3D 图片**。
- **音视频**：Media Foundation NV12 解码 MP4/WebM、自写 NV12→BGRA、CPU 2x 降采样，
  waveOut 音频；`video_play/pause/resume/stop/set_loop/time/...`。
- **内存**：任意地址读写、AOB 扫描、CE 风格 `first_scan` / `next_scan` 数值扫描（exact、
  changed、increased、decreased、range 等，可反复多扫）。
- **UE 反射**：`ue.find / props / functions / get / call`；可调用 `ProjectWorldLocationToScreen` 等 UFunction。
- **输入**：绝对/相对鼠标移动、自动左键、锁定位置且可被脚本移动的窗口。
- **启动器**：内置 DLL；管理员 UAC；PGSTMod 目录缓存检查，不重复释放；支持 Steam 启动和仅注入。

## 已知限制

- 依赖当前游戏版本（1.0.2.3104）的偏移/对象名/UFUNCTION 布局；游戏更新后可能需要重新适配。
- A8 过滤依赖当前 `drinkData+0xA8` 递增的规律。
- 数值内存扫描的首扫是同步的，可写页全扫大约数秒；没有 unknown initial value / 指针扫描。
- 启动器未签名，Windows 可能给出 SmartScreen 提示；需要管理员权限才能注入。
- 仅用于本地单机；请遵守游戏服务条款，不要用于联机或商业分发游戏素材。

## 从源码构建

需要 Visual Studio 2022（C++ 桌面工具集）和 CMake 3.20+。在仓库根目录：

```powershell
cmake -S dll -B dll/build -G "Visual Studio 17 2022" -A x64
cmake --build dll/build --config Release --target PukeyTrainerOverlay
cmake --build dll/build --config Release --target PGSTLauncher

# 把刚编译的 DLL 嵌入启动器（必须做，否则 PGSTLauncher 没有内置 DLL 资源）
python tools/embed_resource.py dll/build/Release/PGSTLauncher.exe dll/build/Release/PukeyTrainerOverlay.dll release/PGSTLauncher.exe
```

`release/PukeyTrainerOverlay.dll` 也可从 `dll/build/Release/` 复制。构建产物目录 `dll/build*/` 已写入
`.gitignore`，不要提交。

## 许可

本项目自有代码为 MIT License（见 `LICENSE`）。第三方组件（Lua、Dear ImGui、inspect.lua、
dkjson）的版权和许可证全文见 `THIRD_PARTY_NOTICES.md` 与 `licenses/`。Windows SDK /
系统 DLL 不随仓库分发。
