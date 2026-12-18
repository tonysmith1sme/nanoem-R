# MME 渲染路径与 DX9 字节码后端

## 当前状态

运行时的绘制队列、渲染目标选择和资源绑定由所有效果编译器共用。默认编译器仍为 `fx9`。新增的 `vkd3d` 路径通过 `plugin_effect` 输出原有 `effect.proto`，宿主仍使用 Sokol 的 D3D11 和 Metal 后端。

本次只完成源码修改和静态检查。下面列出的是后续验证步骤，尚无编译、GPU 运行或画面对比结果。

## 运行时

1. [Technique.cc](../emapp/src/effect/Technique.cc) 按脚本顺序切换目标、清屏和执行 Pass。兼容模式下，返回视口时需要的隐式清屏只在下一个有效 Pass 前执行。已明确清除的通道会保留。循环复用同一个 Pass 时不会永久改写该 Pass 的脚本。
2. [Pass.cc](../emapp/src/effect/Pass.cc) 在一次执行中保留多次 Draw 所需的寄存器和采样器。每条命令记录独立的常量快照。共享寄存器数组扩容后，已有着色器仍按创建时声明的大小提交。全屏四边形按亚像素偏移缓存。
3. [Effect.cc](../emapp/src/Effect.cc) 在每次 Draw 前解析最终的顶点和像素采样器槽位，再根据 RT0 的尺寸、采样数和全部附件格式创建当次绘制计划。脚本选定的逻辑目标保持不变。多目标使用 D3D9 的全局混合参数和各自的写入掩码。
4. [RenderTargetNormalizer.cc](../emapp/src/effect/RenderTargetNormalizer.cc) 只为正在被采样的颜色目标或尺寸、采样数不匹配的目标准备中间纹理。先复制已有颜色，绘制完成后立即按命令顺序写回。拷贝 Pass 不附加原始深度图。显式清色省去读取旧颜色，单独清深度时保留颜色。自动深度图按尺寸和采样数复用，项目首次使用新的深度图时初始化深度。
5. [Project.cc](../emapp/src/Project.cc) 将原串行队列和批量队列写入同一条命令序列。只合并相邻、类型相同且保留附件内容的同一 Pass。清屏、丢弃、视口或裁剪状态变化、回调均有明确边界。重复 Draw 仍会执行。Pass 缓存按真实附件匹配，调试标签不会改变缓存身份。

`ScriptExternal=Color` 只捕获 RT0。当前会报告不连续的颜色槽位、重复输出同一张图、采样当前深度附件以及直接渲染到非零 mip 或切片等不支持的情况。多采样效果的拷贝依赖图形后端对渲染目标的解析，不能据此保证逐样本结果相同。

## 效果编译器选择

| CMake 选项 | 着色器处理方式 | 用途 |
| --- | --- | --- |
| `NANOEM_EFFECT_COMPILER=fx9` | 原有 fx9 路径 | 默认基线 |
| `NANOEM_EFFECT_COMPILER=fx9-next` | fx9-next 自有前端和 SPIR-V 生成器 | 保留现有开发路径 |
| `NANOEM_EFFECT_COMPILER=vkd3d` | SM2/3 字节码、vkd3d-shader、SPIRV-Cross | 可选的 D3D11 和 Metal 路径 |

选择 `vkd3d` 需要与目标架构和工具链兼容的独立 **vkd3d-shader 1.9 或更新版**。可设置 `VKD3D_SHADER_ROOT`，让 CMake 在前缀下的 `include/vkd3d` 或 `include` 查找 `vkd3d_shader.h` 和 `vkd3d_types.h`，在 `lib` 或 `lib64` 查找库。非标准布局可分别设置 `VKD3D_SHADER_INCLUDE_DIR`、`VKD3D_SHADER_LIBRARY`。动态链接时，运行插件的进程还要能加载匹配的动态库。项目不内置这套依赖，缺少依赖时配置会给出错误。

Windows 默认启用 `FX9NEXT_USE_FXC=ON`，使用 Windows SDK 的 [D3DCompile](https://learn.microsoft.com/en-us/windows/win32/api/d3dcompiler/nf-d3dcompiler-d3dcompile) 生成 SM2/3 字节码。关闭该选项或使用其他平台时，第一阶段也由 [vkd3d-shader](https://raw.githubusercontent.com/wine-mirror/wine/master/libs/vkd3d/include/vkd3d_shader.h) 完成。D3D11 宿主仍会将最终 HLSL 编译为 Shader Model 4.1。Metal 入口沿用 `fx9_metal_main`。

切换编译器时使用匹配的宿主和插件。磁盘缓存键包含图形后端、编译器配置名及布局版本。仅替换插件或切换同一后端的 FXC 选项时，验证前应先禁用编译缓存。切回 `fx9` 只切换编译器，运行时保持新版行为。

## 字节码路径及范围

- [Parser.cc](../dependencies/fx9-next/src/Parser.cc) 从预处理后的源码提取 technique、pass、注解、采样状态和编译表达式，遮掉 Effect 专用语法并保留 HLSL 函数体。Windows 按 UTF-8 文件路径打开源码，源文件和包含文件支持 UTF-8 与 CP932。
- [LegacyShader.cc](../dependencies/fx9-next/src/LegacyShader.cc) 为带 `uniform` 实参的入口生成包装函数。按阶段读取 DX9 常量表 CTAB，使用签名连接顶点输出和像素输入。每个阶段可以为同名参数分配不同寄存器。
- [Translator.cc](../dependencies/fx9-next/src/Translator.cc) 映射顶点语义、常量缓冲、纹理和采样器槽位。在像素入口返回处生成 alpha test 和 sRGB 写入处理。宿主在源码处理完后才调用 D3D11 编译器。
- [ProductWriter.cc](../dependencies/fx9-next/src/ProductWriter.cc) 序列化各阶段实际使用的寄存器、纹理关系、采样和渲染状态。任一 Pass 转译失败时拒绝输出不完整的效果包，插件返回诊断。

目前支持常见的 `c#` 浮点常量和单个 `s#` 采样器。单独的 `i#`、`b#` 寄存器组、采样器数组、无法唯一匹配的带参入口及无法映射的顶点输入仍有限制。需要输出状态模拟时要求浮点四分量 COLOR0。预处理器、顶层声明和 Effect 表达式解析仍由 fx9-next 实现，并未覆盖完整的 D3DX Effect 语法。相同纹理的不同采样状态仍受宿主的图像与采样器绑定方式限制。当前没有全量 MME 兼容率结论。

## 后续验证清单

1. 按 README 的依赖流程准备独立构建目录。先在默认 `fx9` 配置检查宿主和插件，再单独验证 `fx9-next` 与 `vkd3d`。启用 `NANOEM_ENABLE_TEST` 后覆盖 [渲染计划和脚本用例](../emapp/test/effect/effect_render_pass_plan.cc) 与 [字节码和元数据用例](../dependencies/fx9-next/test/legacy.cc)。
2. 用同一场景、相机、分辨率和帧号采集无效果基线。按顺序验证单 Pass 材质、重复叠加、两张纹理交替、采样当前输出、混合格式的多目标、单独清深度及 `ScriptExternal` 场景捕获。
3. 在 Windows D3D11 分别检查单采样和多采样。记录每次 Draw 的目标、读取的纹理槽位、寄存器范围和中间结果。确认没有同时把一张纹理作为输入和输出，验证调整窗口大小、重新加载和卸载后的资源生命周期。
4. 在 macOS Metal 重复同一组画面检查。重点检查入口、顶点属性、纹理与采样器索引、矩阵方向和全屏采样偏移。生成 MSL 源码无法代替 Metal 设备验证。
5. 根目录 `MME/` 是本地参考素材，继续由 Git 忽略。对景深、阴影和多阶段滤镜逐项记录首个分歧的 technique、Pass 和渲染目标。把复杂的 ray-mmd 场景单独列出，区分无法解析、无法生成程序、资源绑定错误和画面差异。
