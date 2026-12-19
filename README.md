# SnapLite

Windows 11 x64 轻量截图工具。双击 **SnapLite-v1.0.0.exe** 后，在托盘常驻。

| 入口 | 默认快捷键 | 框选松手后 |
| --- | --- | --- |
| 截图 | <kbd>Shift</kbd> + <kbd>Alt</kbd> + <kbd>Z</kbd> | 显示工具栏。可标注、识别文字、滚动截图或录制。按 Enter 完成 |
| 直接截图 | <kbd>Shift</kbd> + <kbd>Alt</kbd> + <kbd>X</kbd> | 跳过工具栏，立即按设置保存或复制 |

单击托盘图标也能进入普通截图。两个入口共用输出设置，默认保存无损 WebP 并复制图片。

![直接截图演示，按 Shift + Alt + X，拖出选区，松手保存 WebP 并复制](docs/images/quick-capture.gif)

| 想做什么 | 怎么操作 |
| --- | --- |
| 找到截图 | 右键托盘图标 → **打开截图文件夹**。默认在「图片」下的 SnapLite 文件夹 |
| 修改快捷键 | 右键托盘图标 → **设置 → 快捷键**，选中输入框，按下新组合，点「应用」。点「清除」再应用可释放该键 |
| 打开本页 | 设置右上角点 **使用帮助**，或按 **F1** |
| 取消或退出 | **Esc** 直接退出整次截图（文字输入时只取消输入）；右键逐步取消。右键托盘图标 → **退出** 关闭程序 |

<details>
<summary>查看快捷键设置</summary>

<img src="docs/images/shortcuts.png" width="720" alt="默认只绑定截图和直接截图。文字识别、滚动截图、录制等操作可按需设置。">

</details>

## 标注和保存

![编辑工具栏，蓝色大写 T 是文字工具，最右侧为完成](docs/images/toolbar.png)

**点 T → 单击选区 → 输入文字**。Enter 确认，Shift+Enter 换行，双击已有文字重新编辑。

| 绘图 | 修改 | 输出 |
| --- | --- | --- |
| R 矩形 · O 椭圆 | V 选中后拖动 | Enter 按设置完成 |
| A 箭头 · P 画笔 | Delete 删除 | Ctrl+C 仅复制 |
| M 马赛克 | Ctrl+Z 撤销 | Ctrl+S 仅保存 |
| T 文字 | Ctrl+Y 重做 | Ctrl+Shift+S 另存为 |

## 滚动截图和文字识别

按 **Shift + Alt + Z** 框选，再选工具。也可以给文字识别、滚动截图和录制分别绑定全局快捷键，框选后直接启动。默认只注册截图和直接截图两组快捷键。

| 滚动截图 · L | 提取文字 · Ctrl+T |
| --- | --- |
| 在同一屏的蓝框内慢慢下滚。拼接后点「完成」保存，或点「编辑」继续标注。 | 默认用 Windows OCR 把小字放大 2 倍，在本机识别原图。校对后可复制选中部分或全部，按 **Esc** 退出整次截图。 |
| <img src="docs/images/scroll.png" alt="滚动截图侧栏，含长图预览、撤销、重试和完成" width="300"> | <img src="docs/images/ocr.png" alt="可编辑的文字识别结果和复制按钮" width="455"> |

长图编辑时，滚轮上下浏览，Ctrl+滚轮缩放。识别缺少语言包时，可在 Windows 语言设置中添加文字识别功能。

## 录制动图

按 **Shift + Alt + Z** 在单屏内框选，按 **W**。默认倒计时 1 秒，点「停止」保存 WebP 动图。

<img src="docs/images/record.png" alt="录制控制条，显示时间、暂停、取消和停止" width="388">

## 保存位置和格式

右键托盘图标 → **设置 → 保存与复制**。点「更改」选目录，点「打开」查看文件。支持 WebP、PNG、JPEG、BMP，可单独开启保存或复制。

<img src="docs/images/settings.png" alt="SnapLite 保存与复制设置，包含保存位置、打开文件夹、图片格式、命名模板和应用按钮" width="720">

<details>
<summary>更多设置与可选 OCR 扩展</summary>

- **常规** 可开启登录启动、改为每次先编辑，或关闭成功通知。移动程序后重新应用设置以更新登录启动路径。
- **滚动截图、录制** 可单独选目录。录制还可调整帧率、时长、分辨率和鼠标指针。
- **文字识别** 可选原图识别、更换语言或关闭服务。内置 OCR 按需启动，使用系统的 .NET Framework 4.8 和 Windows 识别语言包；缺少 .NET Framework 4.8 时点击提取文字会提示并可打开微软官方下载页，截图、标注和保存不受影响。
- 如需接入其他服务，在程序旁创建 `ocr-providers.json`，参见[配置示例](workers/ocr-providers.example.json)和[进程协议](workers/Wire.cs)。选择联网服务时，每次发送前需确认目标地址。

为兼容旧版本，设置仍保存在当前用户的 `HKCU\Software\LightSnap`。换电脑只需复制 SnapLite-v1.0.0.exe。

</details>

<details>
<summary>命令行</summary>

| 命令 | 行为 |
| --- | --- |
| `SnapLite-v1.0.0.exe` | 启动托盘。已运行时唤起截图 |
| `SnapLite-v1.0.0.exe --capture` | 普通截图，框选后显示工具栏。兼容 `--edit` |
| `SnapLite-v1.0.0.exe --direct` | 直接截图，框选松手后按预设输出 |
| `SnapLite-v1.0.0.exe --fullscreen` | 直接输出整个虚拟桌面 |
| `SnapLite-v1.0.0.exe --settings` | 打开托盘设置 |
| `SnapLite-v1.0.0.exe --folder` | 打开截图目录 |
| `SnapLite-v1.0.0.exe --ocr` | 框选后直接提取文字 |
| `SnapLite-v1.0.0.exe --scroll` | 框选后打开滚动截图 |
| `SnapLite-v1.0.0.exe --record` | 框选后按预设开始录制 |
| `SnapLite-v1.0.0.exe --stop-recording` | 停止当前录制 |

截图与 OCR 会按需启动同一个 EXE 的子进程，完成后释放屏幕缓冲和识别资源。托盘不持续采集屏幕。

</details>

## 从源码构建

使用 Windows 11 x64，安装 Visual Studio 2022 的 C++ 桌面开发工具、Windows 11 SDK 和 CMake 3.25 或更新版本。构建 Windows OCR 需要系统自带的 .NET Framework 4.8 编译器与 Windows 元数据。首次配置会下载并校验 libwebp 1.6.0。

在项目根目录打开 PowerShell。以下命令生成用于发布的单个文件 `dist\SnapLite-v1.0.0.exe`。

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=OFF
cmake --build build --config Release --target SnapLite --parallel
cmake --install build --config Release --prefix dist
```

使用 Ninja 时，请在 x64 Developer PowerShell 中将生成器和架构选项替换为 `-G Ninja -DCMAKE_BUILD_TYPE=Release`。已有解压好的官方 libwebp 源码时，可在配置阶段设置 `-DFETCHCONTENT_SOURCE_DIR_LIBWEBP=<绝对路径>` 进行离线构建。

## 测试

```powershell
cmake -S . -B build-tests -G "Visual Studio 17 2022" -A x64 -DBUILD_TESTING=ON
cmake --build build-tests --config Release --parallel
ctest --test-dir build-tests -C Release --output-on-failure --no-tests=error
```

默认回归使用合成图卡、内存中的图片和隔离桌面。需要能够创建桌面的 Windows 用户会话。测试覆盖托盘、快捷键冲突和持久化、单文件运行、截图编辑、PNG 和剪贴板格式、滚动拼接、WebP 录制与 OCR 故障恢复。

## 第三方许可

[libwebp](https://developers.google.com/speed/webp) 静态链接到程序，其版权声明、许可、专利授权和作者名单已嵌入 EXE。打开「设置 → 关于 → 查看许可」即可查看。

[交互规格](SPECIFICATION.md) · [验证记录和待测场景](tests/acceptance.md)
