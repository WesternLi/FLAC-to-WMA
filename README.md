# FLAC → WMA 转换器

把 FLAC 音频转换为 WMA（**优先 WMA Lossless**），并把 FLAC 里的**标签与内嵌专辑封面**完整写入输出的 WMA 文件。带图形界面，也可用命令行。

---

## ⚠ 关于 WMA Lossless 编码器（重要，请先读）

WMA **Lossless（无损）编码器**在现代 Windows（Windows 10 / 11）上**通常不可用**——系统一般只带 WMA 的**解码**器。微软早已停止维护 Windows Media 编码。本项目对本机做了详尽验证，结论如下：

| 编码途径 | 结果 |
|---|---|
| Media Foundation Sink Writer | 所有 WMA（含无损/有损）`Finalize` 均失败，无法产出 |
| WMF SDK `IWMCodecInfo` | 只暴露 WMA Voice(0x0A)/V8(0x161)/V9(0x162) 有损，**无 Lossless(0x163)** |
| WMA 编码器 MFT 枚举输出类型 | 222 种输出类型中**无一是 Lossless** |
| MFT `ICodecAPI` 配置模式 | 接口不可用（`E_NOINTERFACE`） |
| IWMWriter 手工构建 Lossless profile | 被拒（`NS_E_INVALID_CODEC`） |

**本程序的行为**：
- 启动转换时自动检测系统是否有 **WMA Lossless(0x163) 编码器**：
  - **有**（例如较老的 Windows / 装了完整 Windows Media 组件的系统）→ 输出真正的 **WMA Lossless**，任意采样率/声道/位深均可。
  - **没有**（现代 Windows 10/11 多数情况）→
    - 若勾选了「**允许降级为 WMA 有损**」→ 输出 **WMA V9/Pro 有损**（可用的最高质量 WMA），并在状态里标明「有损」。
    - 若未勾选 → 该文件报错「**WMA Lossless 编码器不可用**」，不产出文件。

> 也就是说：**想要真正的 WMA Lossless，需要在带无损编码器的 Windows 上运行本程序**。在本机上若想得到文件，需勾选「允许降级为 WMA 有损」，但那是**有损**，不是无损。

---

## 功能

- **FLAC 解码**：用 Windows Media Foundation（Windows 10+ 自带 FLAC 解码器），必要时回退到 `ffmpeg.exe`。
- **元数据迁移**：解析 FLAC 的 Vorbis Comment 与 PICTURE 块，把标题、艺术家、专辑、专辑艺术家、作曲、流派、年份、音轨号、碟号、备注、版权、出版、歌词、ISRC 等写入 WMA。
- **专辑封面**：把 FLAC 内嵌封面写入 WMA 的 `WM/Picture`（与 Windows Media Player 相同的格式：`type(1) + 大小(4,LE) + MIME(UTF-16) + 描述(UTF-16) + 图片`），图片过大时自动用 WIC 压缩。
- **GUI**：文件列表、批量转换、拖放添加、输出目录选择、转换进度、开始/停止。
- **命令行**：便于批处理与测试。

---

## 目录结构

```
src/
  gui.cpp          Win32 图形界面
  convert.cpp/.h   单文件转换流程（解码→编码→元数据）
  wma_write.cpp/.h WMA 编码(IWMWriter) + 标签/封面写入
  pcm_decode.cpp/.h FLAC 解码(Media Foundation / ffmpeg 回退)
  flac_meta.cpp/.h FLAC 元数据解析(标签 + 封面)
  pcm.h            PCM 格式定义
  util.cpp/.h      字符串/路径/COM 工具
tools/
  flac2wma_cli.cpp 命令行工具
  make_test_flac.py 生成带封面的测试 FLAC（测试用）
build.bat          MSVC 构建脚本
```

---

## 构建

需要 Visual Studio（含「使用 C++ 的桌面开发」）或 Build Tools，Windows SDK 10+。

```bat
build.bat          :: 编译 GUI(flac2wma.exe) + 命令行(flac2wma_cli.exe)
build.bat gui      :: 只编译 GUI
build.bat cli      :: 只编译命令行
```

产物在 `build\` 目录。若 `vcvars64.bat` 不在脚本预置的路径，可设环境变量 `MSVC_VCVARS` 指向它。

---

## 用法

### 图形界面
运行 `build\flac2wma.exe`：
1. 「添加文件…」/「添加文件夹…」或直接把 `.flac` 拖进窗口。
2. 选择输出目录（与源文件相同 / 指定目录）。
3. 勾选「写入标签」「写入封面」；本机无无损编码器时勾选「允许降级为 WMA 有损」。
4. 「开始转换」。

### 命令行
```bat
flac2wma_cli.exe <输入.flac> [选项]
  -o <目录>       输出目录（默认与源文件相同）
  --no-tags       不写入标签
  --no-cover      不写入封面
  --overwrite     覆盖已存在的文件
  --allow-lossy   无损编码器不可用时降级为 WMA 有损
```

---

## 说明

- 输出为 `.wma`（ASF 容器）。
- WMA Lossless 支持 16/24 位、最高 192 kHz；位深 ≤16 位用 16 位容器，>16 位用 24 位容器。
- 有损降级时，只有 WMA 有损码率阶梯覆盖到的采样率/声道/位深组合才能转换（如 44.1 kHz/48 kHz 立体声 16/24 位均可）；WMA 无损则无此限制。
- 封面优先取 FLAC 中「正面封面」(type 3)，否则取第一张。
