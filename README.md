# ArenaPreview · 黑剑战斗区域三维重建

三维重建课程作业。以《艾尔登法环》天空城的黑剑战斗区域为参考，保留可自由取景的环形大殿、从破口可见的外景，以及可在 Sequencer 编辑的角色过场与建筑漫游。殿外按室内可见范围搭建，未覆盖整座天空城。

[打开 UE 工程](ArenaPreview/ArenaPreview.uproject) · [查看 Blender 模型](Blender/) · [浏览全部截图](screenshots/) · [上游 ProjectER](https://cnb.cool/Bernkastel299792458/ProjectER) · [许可证](LICENSE)

![从主殿入口望向金色纹章，破损穹顶外可见悬浮的建筑残骸](screenshots/01-hall.jpg)

## 本次提交

本仓库收录完整的 ArenaPreview 工作工程、3 个独立 Blender 源文件、2 个模型生成脚本、渲染插件和制作源码。展示部分保留从 5 条本地视频中选出的 12 张原分辨率截图。仓库不含视频、原始参考文件、完整 ProjectER 下载库、引擎、编译产物、个人设置或开发备份。UE 直接读取已导入的资产和已保存的序列，无需另行下载上游工程或运行建模脚本。

## 建筑与外景

| 殿内俯视与环形地坪 | 远塔、飞龙与悬浮碎石 |
| --- | --- |
| ![主殿俯视](screenshots/02-overhead.jpg) | ![破口外的飞龙与远塔](screenshots/03-stormwing.jpg) |
| **环廊与侧光** | **石柱浮雕与烛火** |
| ![环廊的石阶与拱门](screenshots/04-arcade.jpg) | ![烛光下的柱身雕刻](screenshots/05-carvings.jpg) |

## 角色过场

| 死亡卢恩与黑烟 | 红黑火焰爆发 |
| --- | --- |
| ![角色走近卢恩](screenshots/06-rune.jpg) | ![火焰从角色脚下向外爆发](screenshots/07-eruption.jpg) |

下图对齐伸手触碰卢恩的镜头。左侧为参考片第 37.5 秒，右侧为 UE 序列第 660 帧（27.5 秒）。两者相差 10 秒是因为重建从参考片第 10 秒开始。

![伸手特写，左为参考片，右为 UE 5.8.2 渲染](screenshots/08-comparison.jpg)

## 编辑器与 G-Buffer

| UE 编辑器中选中的石柱 | 同一石柱的线框视图 |
| --- | --- |
| ![石柱及其变换和材质属性](screenshots/09-editor.jpg) | ![石柱和周围建筑的线框](screenshots/10-wireframe.jpg) |
| **Buffer Visualization 通道总览** | **World Normal 世界空间法线** |
| ![固定机位的缓冲区总览](screenshots/11-buffers.jpg) | ![同一机位下的世界空间法线](screenshots/12-normals.jpg) |

## 打开与播放

本机验证环境为 Windows x64、UE 5.8.2 源码构建、DX12 / SM6 和 Blender 5.4.0 Alpha。UE 工程含 C++ 渲染插件，首次在新机器上打开需要匹配的 C++ 工具链和 Windows SDK。截图可直接在 GitHub 上查看。

1. 用 Git 克隆后，在仓库根目录执行 `git lfs install --local` 和 `git lfs pull`。Git LFS 管理 513 个 UE 资产包、9 张地图和 3 个 Blender 模型。可运行 `git lfs fsck` 检查文件完整性。
2. 使用 UE 5.8.2 对应的编辑器。若系统无法识别 `.uproject` 中保存的本机引擎标识，右键工程选择 **Switch Unreal Engine version**，选择自己的 5.8.2 构建。
3. 如果提示缺少模块，请先编译 `ArenaPreviewEditor`。下面是本机对已编译好的 UE 源码树验证过的 PowerShell 命令。将第一行改为本机的 Engine 目录，在仓库根目录运行。

```powershell
$Engine = 'D:\UE_5.8.2\Engine'
$Project = (Resolve-Path '.\ArenaPreview\ArenaPreview.uproject').Path
& "$Engine\Build\BatchFiles\Build.bat" ArenaPreviewEditor Win64 Development "-Project=$Project" -WaitMutex -NoHotReloadFromIDE -NoEngineChanges -NoUBA -UsePrecompiled
& "$Engine\Binaries\Win64\UnrealEditor.exe" $Project
```

4. 在内容浏览器中先打开对应地图，再打开主序列，锁定 **Camera Cuts**，从第 0 帧播放。自由观察时关闭锁定，使用右键配合 WASD。选中物体后按 F 聚焦，按住 Alt 拖动鼠标左键环绕。

| 用途 | 地图 | 主序列 | 显示帧 |
| --- | --- | --- | --- |
| 角色过场 | [Preview/ArenaFinal](ArenaPreview/Content/Preview/ArenaFinal.umap) | [Cinematic/LS_AshenPassage](ArenaPreview/Content/Cinematic/LS_AshenPassage.uasset) | 0–1037 |
| 建筑展示 | [Preview/ArenaArchitecture](ArenaPreview/Content/Preview/ArenaArchitecture.umap) | [Architecture/LS_HallOfStorms](ArenaPreview/Content/Architecture/LS_HallOfStorms.uasset) | 0–1439 |

默认地图是 ArenaFinal。过场第 532 帧进入手部特写，第 774 帧切到爆发前的背面机位，第 966 帧开始黑场。建筑展示使用独立地图，移除了人物、卢恩和爆发特效。两个序列均为 24 fps，可在 **Movie Render Queue** 加载 [MRQ_Ashen_1080p](ArenaPreview/Content/Cinematic/MRQ_Ashen_1080p.uasset) 导出 1920 × 1080 PNG。

## UE 运行所需目录

保留 [ArenaPreview](ArenaPreview/) 的目录结构。以下路径均相对于该工程。地图和序列通过 UE 包路径引用材质、骨架、贴图及子序列，单独复制地图会丢失依赖。

| 目录或文件 | 用途 |
| --- | --- |
| [ArenaPreview.uproject](ArenaPreview/ArenaPreview.uproject)、[Config](ArenaPreview/Config/) | 工程描述、启动地图、渲染与输入设置 |
| [Plugins/ERRender](ArenaPreview/Plugins/ERRender/) | ERPipeline 模块源码、插件描述与 Shaders，注册材质使用的着色器路径 |
| [Content/Preview](ArenaPreview/Content/Preview/) | 两张主地图、阶段地图、地坪材质 |
| [Content/Cinematic](ArenaPreview/Content/Cinematic/) | 角色过场、飞龙和特效子序列、角色骨架、近景网格、材质与共用 MRQ 预设 |
| [Content/Architecture](ArenaPreview/Content/Architecture/)、[Content/Outlook](ArenaPreview/Content/Outlook/) | 建筑漫游序列、飞龙、碎片、云层与远景材质 |
| `Content/asset`、`material`、`environment`、`other` | 建筑网格、碰撞、纹理、母材质与公共资源 |
| `Content/parts`、`chr`、`Portrait`、`RitualCharacter` | 角色部件、皮肤、衣饰、发丝、噪声贴图及共享材质 |
| `Content/Atmosphere`、`Ritual`、`AshenRite`、`DeathRune` | 氛围、金纹、烛火、烟火及早期特效版本。保留早期地图的配套资源 |

[FinalSource](ArenaPreview/FinalSource/) 保存 HLSL 源文件和选用的 UE Python 工具。材质与关键帧已写入 UE 资产。仅当需要重出画面时使用脚本，运行时可能覆盖同名输出。录屏脚本额外依赖支持 `gfxcapture` 和 `h264_nvenc` 的 FFmpeg、NVIDIA 显卡与可见的 UE 窗口。

## 素材来源与制作分工

上游为 [Bernkastel299792458 / ProjectER](https://cnb.cool/Bernkastel299792458/ProjectER)，对应[工程目录](https://cnb.cool/Bernkastel299792458/ProjectER/-/tree/master/Project)。本地取材版本为 `f95b739efa51bc8cf7390004af1e24a8159a0c56`。该版本的 README 标注 UE 5.9，本项目使用 UE 5.8.2 适配副本。

| 部分 | 上游素材 | 本项目工作 |
| --- | --- | --- |
| 主殿与远景建筑 | `asset/aeg/aeg240`、`asset/mappiece/m13` 和 `LI_FarumAzula` 的布局数据 | 按原始变换恢复 421 个建筑实例，另用 26 种网格布置 96 个远景实例，适配部分资源与碰撞，调整取景、遮挡和远景材质 |
| 金色纹章和蜡烛 | `aeg240_405` 的原纹路、贴图与 `aeg247_012–018` 的烛身 | 调整 `MI_Sigil` 发光与反射，自制烛火材质及局部灯光 |
| 女性角色与动作 | `FC_F_0000` 身体、FG 脸部组件、`HR_A_0008` 发型、`BD_F_2760` 和 `LG_F_2760` 服饰，行走参考 `c0000/a000_020000` | 组合部件、修形脸部与手指、调整发片与权重，新增首饰和发饰，扩展至 69 骨，重定向步态并制作转身、伸手、收手与防御动作 |
| 外景与特效 | 复用 `c2110_noise_a` 噪声贴图、已有网格和引擎基础几何 | 自建飞龙和碎石，制作风暴、黑烟、死亡卢恩、红黑火焰、余烬及衣裙发丝动态 |
| 渲染与镜头 | 保留上游 ERRender 中的 ERPipeline 源码和着色器 | 精简插件描述，制作两套地图与主序列，设计相机、对焦、布光、材质参数动画及展示录屏 |

按相对路径和文件哈希核对，在 522 个 UE 包中有 433 个与上游同路径文件完全一致，8 个同路径文件经过适配，另有 81 个包在上游没有同路径文件。这 81 个包也包含基于已有素材组装、重导入或派生的资产，不能据此认定为全部从零建模。

### 可独立打开的 Blender 源模型

| 文件 | 来源与内容 |
| --- | --- |
| [Stormwing.blend](Blender/Stormwing.blend) | 自建四翼飞龙，20 根骨骼和扑翼循环。三条龙在 UE 里共用模型 |
| [Splinters.blend](Blender/Splinters.blend) | 自建漂浮碎石，1,619 块石片组成 HighShards、CinderBelt 和 BrokenCrest 三组网格 |
| [PerformanceClose.blend](Blender/PerformanceClose.blend) | 基于 ProjectER 部件改造的最终近景角色，含 9 个网格和 69 根骨骼。首饰等新增几何合在角色中。最终材质与整段动作保存在 UE 内 |

飞龙和碎石的 [Blender 生成脚本](Blender/Generators/) 随附。脚本会清空当前 Blender 会话中的场景并在脚本旁输出模型，请在单独的后台 Blender 进程中运行。直接打开上表的模型无需执行脚本。

## 提交检查与许可

- 在从 Git 暂存区检出的干净副本中编译通过，重新打开两张主地图，Map Check 均为 0 错误、0 警告。抽查角色、飞龙、镜头及序列，主地图、主序列和渲染预设合计引用 440 个不同的 `/Game` 包，未发现缺失的项目包。
- 3 个 Blender 文件均已在禁用自动执行脚本的情况下重开，没有外部链接库或未打包的文件依赖。完整 UE 项目保留 513 个 `.uasset` 和 9 张 `.umap`。
- 本项目新增的代码、着色器和文档采用 [MIT 许可证](LICENSE)。同一文件保留 ProjectER 的 MIT 版权及许可声明。第三方游戏内容、参考画面、商标、Unreal Engine 等不因本仓库的许可获得额外授权。对比截图左侧取自参考片，公开分发前请单独核对相关授权。
