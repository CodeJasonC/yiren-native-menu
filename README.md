# Yiren Native Menu

Windows x64 / C++17 原生 DLL 项目，构建产物为 `function.dll`。当前源码快照包含 R57 的位移预测修复。

本目录只包含生成该 DLL 所需的源码、UI 和第三方依赖。代码注释已清理，第三方版权及许可证声明保留在 `THIRD_PARTY_LICENSES.txt`。

## 功能

| 模块 | 内容 |
| --- | --- |
| Vision | 角色方框、血量、精力、距离、技能状态、攻击阶段与碰撞体显示 |
| Evade | 自动闪避、身外身闪避独立开关、命中时刻与动作窗口预测 |
| 自动格挡 | 格挡总开关、身外身防御独立开关 |
| Combat | 自动进攻、擒拿、防御反击、Q/E 应对与输入优先级管理 |
| PVE | 独立总开关；启用后使用 F6、F7、F8 控制对应功能 |
| 菜单与设置 | 独立菜单窗口、热键设置、配置保存和加载 |

## 构建

使用 Windows x64，准备 CMake 3.20 或更新版本、Ninja 和 Zig，并将它们加入 `PATH`。下面沿用项目现有的 Zig / Ninja 构建方式，在项目根目录的 PowerShell 中执行：

```powershell
$zigPath = (Get-Command zig -ErrorAction Stop).Source

cmake -S . -B build -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  "-DCMAKE_C_COMPILER=$zigPath" `
  "-DCMAKE_C_COMPILER_ARG1=cc" `
  "-DCMAKE_CXX_COMPILER=$zigPath" `
  "-DCMAKE_CXX_COMPILER_ARG1=c++" `
  "-DCMAKE_C_FLAGS=-target x86_64-windows-gnu" `
  "-DCMAKE_CXX_FLAGS=-target x86_64-windows-gnu"

cmake --build build --target nebula_menu -j 4
```

输出文件为 `build/function.dll`。构建结果只写入构建目录，不自动复制到任何游戏或启动器目录。

构建所需的 Dear ImGui、MinHook 和菜单 UI 源码已包含，无需下载游戏文件或复制预编译依赖。字体在运行时从 Windows 字体目录读取。

## 源码结构

| 文件或目录 | 作用 |
| --- | --- |
| `dll_main.cpp` | DLL 入口、窗口就绪检查和工作线程启动 |
| `menu_main.cpp`、`page_*.cpp`、`settings.cpp` | 菜单窗口、功能页面和配置持久化 |
| `d3d12_overlay.cpp`、`imgui_shared.*` | Direct3D 12 绘制和共享 UI 状态 |
| `esp_overlay.cpp` | 游戏接口解析、角色采样、绘制与主调度 |
| `esp_combat.inl` | 攻击状态、动画帧、碰撞数据采样 |
| `esp_spawn_prediction.inl` | 派生技能对象和碰撞范围预测 |
| `esp_dodge_motion.inl` | 当前速度、加减速、曲线和停止命令的分段位移预测 |
| `esp_auto_dodge.inl`、`esp_dodge_plan.inl` | 威胁判断、闪避方向、触发时机和防御决策 |
| `esp_dodge_input.inl` | 按下与释放配对、请求确认、动作占用和左键处理 |
| `esp_dodge_timing.h`、`esp_attack_policy.h` | 时序模型与战斗策略 |
| `esp_geometry.h`、`esp_icon_cache.h`、`esp_send_input.h` | 几何计算、图标缓存和输入辅助 |
| `ui/` | 当前 DLL 使用的菜单布局、主题和控件 |
| `third_party/` | 当前 DLL 实际构建所需的 Dear ImGui 和 MinHook 文件 |

## 时序说明

闪避触发使用以下关系：

```text
发送时刻 = 预计命中时刻 - 实测动作启动耗时 - 已学习的完美判定阶段
```

动画窗口分支和通用碰撞分支共用位移轨迹。预测会考虑地面移动的当前速度、加减速、曲线切换和显式停止；不能确定未来移动时保留未知状态。来不及对准完美窗口时，仍可进入普通位移兜底。

完美闪避效果依赖技能数据、输入时延和游戏实际判定，不保证每次触发。游戏更新后，接口、字段或动画数据可能需要重新适配。

## 许可

主项目暂未指定许可证，本目录未添加主项目 `LICENSE`。第三方组件及内嵌代码的版权和许可证声明见 [THIRD_PARTY_LICENSES.txt](THIRD_PARTY_LICENSES.txt)，其声明仅适用于对应组件。
