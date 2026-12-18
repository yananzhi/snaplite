# SnapLite 0.6 验证记录

当前目标见[交互规格](../SPECIFICATION.md)。2026-12-18 在 Windows 11 x64 中文版 26300 上验证，使用 MSVC 19.44、Ninja、Release。双屏物理尺寸为 3840 × 2160 和 3072 × 1920，右屏向下偏移 145 像素。桌面测试使用自绘图卡，自动回归主要使用隔离桌面。

## 发布结果

关闭 BUILD_TESTING 后构建并安装，发布文件只有 SnapLite.exe，大小 1,091,072 字节。以下为本次本地 Release 文件的 SHA-256。仓库只发布源码、文档、演示图片和测试。

```text
B578982E1A78EA6D5BB9951E857F4F753F74ACD0392C35C15A9A7B94408150CE
```

更名为 SnapLite 并接入 GitHub 帮助后，启用测试的构建通过 28/28 项 CTest，耗时 67.82 秒。windows.tray 通过替身检查八个页面的帮助入口、F1 和长按去重。新发布文件另通过单文件托盘和 OCR 测试。以下双屏、热键、录制、预览采样和性能数据来自同版本更名前的构建。

| 验证范围 | 本轮观察 |
| --- | --- |
| 托盘及热键 | 旧进程退出后，Windows 允许注册 Shift+Alt+Z 和 Shift+Alt+X。新版驻留后通过 SendInput 分别触发，前者显示遮罩，后者框选后显示编辑栏，取消均返回托盘。单次可响应耗时约 311 和 249 ms |
| 设置 | windows.tray 覆盖配置保存、重启、重复键、快捷键占用回滚、恢复默认、跨页校验、样式记忆和打开目录命令。未实际改动登录启动项 |
| 快速截图 | windows.quick_capture 在三个独立会话中验证松手直接输出、Ctrl 或 E 转编辑、重选、标注后 Enter 完成。禁用复制，逐像素解码核对自定义中文路径中的唯一无损 WebP |
| 图片输出 | core.autosave 验证 WebP 无损及有损、PNG、JPEG、BMP、同名保护、日期和独立目录。另测保存对话框、异常路径、DIB 与 DIBV5 格式和模拟剪贴板占用 |
| 双屏 | capture_tests 在真实桌面接缝绘制 480 × 400 测试条，左右各占 240 像素，读回差异 0 像素 |
| 长图预览 | 隔离桌面上反复缩放 6 轮并核对缓冲复用。50%、100%、200% 下标注位置及 PNG 一致，背景擦除消息未清空画面。另在真实桌面上将 640 × 12000 的双色测试图滚动和缩放 48 次，预览中心采样 97 次，两种条纹均出现，采到背景 0 次。单点采样无法排除每处、每帧或其他设备上的闪烁 |
| 真实桌面滚动 | 144 DPI 的默认预览为 468 × 432 物理像素，选区保留。高度依次为 300、383、466、383、466 像素。普通拼接和裁边后进入编辑两条路径，结果都与图卡逐像素一致 |
| 真实桌面录制 | 320 × 200 合成色块动态预览 3040 ms，静态压为单帧，向测试窗口模拟显示变化后保留 3044 ms。颜色匹配。另有静态与动态编码、暂停、丢帧和失败恢复自动测试 |
| OCR 与单文件 | 将发布 EXE 单独复制到含中文及空格的临时目录，验证托盘、设置、内嵌许可及退出。对发布文件运行 OcrTests，实际调用本机 Windows OCR，覆盖放大、原图及尺寸回退。异常响应、取消和联网确认使用测试适配器，未发送真实截图 |

## 性能与未达标项

| 编号 | 结果 |
| --- | --- |
| P01 | **未达标**。双屏解锁，预热 3 次后启动独立截图进程 30 次，失败 0 次。P50 为 222.97 ms，P95 为 334.21 ms，最大 373.09 ms。目标 100 / 180 ms。程序入口到采集完成平均 135.40 ms，创建和绘制遮罩平均 66.92 ms，桌面合成等待平均 3.96 ms。总耗时另含进程启动 |
| P03 | 合成双屏测试进程启动退出 100 次，单会话重选、标注、撤销 100 次。峰值私有提交分别为 113.53 和 118.65 MiB，低于 180 MiB。编辑阶段 GDI 53–60、USER 66–68，首尾句柄均为 409。退出后无残留测试进程和输出文件 |
| P05 | 1280 × 720、10 fps 合成帧，最长 15 秒。滚动 150 帧无丢帧，峰值 44.36 MiB，停止至首帧预览 8.91 ms。静态合为单帧，30.94 MiB、6.68 ms。高噪声达到保护阈值后在 6.30 秒收尾，63 帧中丢 1 帧，343.12 MiB、194.78 ms。逐帧解码检查通过。数据只覆盖编码与预览 |
| P06 | 正式托盘闲置时一次采样私有内存 2,334,720 字节，未加载 CLR、Python、Torch 或 ONNX。合成截图的 200 次进程采样未发现识别运行时 |

## 继承的验收项

以下保留旧验收编号。原有「无托盘、无热键」和「六个外置模型文件」两项按当前规格替换。已有部分自动化证据的场景，仍列出缺少的实机验证。

| 编号 | 待核对的行为 |
| --- | --- |
| S01、S04、S06 | 实体按键后立即拖选能接住首次按下。检查系统登录启动及退出释放。在缺少识别语言包的电脑上截图、复制、保存 |
| G04、G06、L03、L05 | 在不同缩放率下跨屏移动和缩放，检查右屏局部偏移、跨屏实时操作提示，以及选择时断开副屏后的恢复 |
| I01、I02、I06 | 在画图、常用聊天工具和文档软件粘贴色卡。真实剪贴板短占用 50 ms、持续占用 2 秒后重试。测试环境拒绝创建专用窗口站，现有回归使用模拟剪贴板 |
| E04、E07 | 不同颜色与笔宽的标注在保存后保持独立，检查样式菜单、绘制中取消以及文字面板快捷键的焦点 |
| L01、L02、L07 | 验证控制条在不同显示器边缘不入图、浏览器与聊天应用内交互正常、录制中重复触发快捷键不会叠加遮罩 |
| J07–J10、J13 | 浏览器、PDF、含固定栏的聊天列表、触控板惯性、动态局部区域、停留后撤销和自动滚动失焦。用实际长文章复核闪烁和接缝 |
| R06、R08、R11 | 在浏览器播放动画并对表时长，实测指针开关、倒计时取消、重录和另存取消 |
| O01、O09 | 断网环境及缺语言包设备测试，确认原图识别不受标注干扰，校对后仅复制选中文本 |
| P01、P02、P04、P05、P06 | 优化双屏启动并复测，三次重启首启、五次全局热键、画笔和复制延迟、含真实采集的 15 秒录制、正式截图启动的模块采样 |
| Z01–Z05 | 无开发环境的第二台设备迁移，普通账户断网启动，异常退出后的残留，受保护内容、HDR、远程桌面及不同显卡组合 |

## 复现方法

在 x64 Developer PowerShell 中按 [README](../README.md) 构建发布版。下列命令使用 Ninja 单配置生成器，测试目录位于工程根目录的 build-tests。启动测量用 Python 3 标准库。每次测量需指定新的 CSV 文件名。

```powershell
cmake -S . -B build-tests -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build-tests --parallel
ctest --test-dir build-tests --output-on-failure --no-tests=error
cmake --build build-tests --target windows_stress record_bench scroll_desktop record_desktop
build-tests\windows_stress.exe build-tests\SnapFixture.exe build-tests\stress.csv
build-tests\src\live\record_bench.exe scroll
build-tests\src\live\record_bench.exe static
build-tests\src\live\record_bench.exe noise
build-tests\resident_tests.exe dist\SnapLite.exe --tray-only
build-tests\src\ocr\Release\OcrTests.exe (Resolve-Path dist\SnapLite.exe).Path
Get-FileHash -LiteralPath dist\SnapLite.exe
```

以下测试会显示图卡和遮罩。双屏桌面保持解锁，关闭其他截图会话，逐条执行，避免其他置顶窗口遮挡图卡。长图采样使用主屏左上角的测试窗口，主屏至少需 1080 × 860 像素。

```powershell
build-tests\capture_tests.exe --desktop
build-tests\long_editor.exe --desktop-preview
build-tests\src\scroll\scroll_desktop.exe
build-tests\src\scroll\scroll_desktop.exe --edges
build-tests\src\live\record_desktop.exe
build-tests\src\live\record_desktop.exe --still
build-tests\src\live\record_desktop.exe --interrupt
python -B tests\windows\bench_start.py --exe dist\SnapLite.exe --monitors 2 --warmup 3 --runs 30 --out build-tests\startup.csv
```
